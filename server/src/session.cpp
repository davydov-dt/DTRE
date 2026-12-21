#include <openrts/server/session.hpp>

#include <algorithm>
#include <chrono>
#include <thread>
#include <cstdio>
#include <ctime>
#include <exception>
#include <iostream>

#include <openrts/core/core.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/server_log.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;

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
    options.counts = counts;
    options.time_of_day = settings.time_of_day;
    options.admit = settings.admit;
    options.consoles = settings.consoles;
    options.dispatcher_password = settings.dispatcher_password;
    options.host_nick = settings.host_nick;
    options.host_token = settings.host_token;
    options.discord_join = settings.discord_join;
    options.public_address = settings.public_address;
    options.max_players = settings.max_players;
    options.fast_positions = settings.fast_positions;
    options.server_runs_trains = settings.server_runs_trains;
    options.physical_air = settings.physical_air;
    options.udp_positions = settings.udp_positions;
    options.voice = settings.voice;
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
    s.dumping_ = std::make_unique<DumpingTransport>(*s.tcp_, *s.dump_);
    s.game_ = std::make_unique<GameServer>(*s.dumping_, options, route.network(), route.signals());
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
    game.set_console_commands([&game, &route](const std::string_view line) {
        const auto words = command_words(line);
        if (!words.empty() && (core::fold_case(words[0]) == "quit" || core::fold_case(words[0]) == "exit")) return std::string(tr("not from a console"));
        bool ignored = false;
        return run_command(game, route, line, ignored);
    });
    game.set_console_place([&game, &route](const net::ConsolePlace& place) { return place_cars(game, route, place); });
    game.set_station_routes(&route.station_routes());
    if (settings.autosave_minutes > 0.0) keep_previous_autosave(route);
    // The industry's statistics go on from the last run on this route.
    if (const auto line = load_industry(game, route); !line.empty()) lines.push_back(line);
    s.industry_saved_ = game.industry().changes();
    lines.push_back(trf("listening on port %u", static_cast<unsigned>(s.tcp_->port())));
    return session;
}

ServerSession::~ServerSession() {
    server_activity(ServerActivity::saving);
    if (game_ && route_ && settings_.autosave_minutes > 0.0) (void)autosave_placement(*game_, *route_);
    if (game_ && route_ && game_->industry().changes() != industry_saved_) (void)save_industry(*game_, *route_);
    // Protocol v2's goodbye, a moment to go out before the sockets shut.
    if (game_ && game_->farewell() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(200));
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
                game_->received(event.connection, event.id, event.body, {.train = event.stamp_train, .version = event.stamp_version});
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
    game_->tick(now);
    // Trains lifted off the track once their player's openRTS sent their
    // state (lift_train; told in the journal and to the consoles).
    (void)finish_lifts(*game_, *route_);
    // The packet dump stopped by itself (its size limit, a write error).
    if (const auto stopped = dump_->take_stopped(); !stopped.empty()) game_->log_line(stopped);
    if (settings_.autosave_minutes > 0.0 && now - autosaved_at_ >= settings_.autosave_minutes * 60.0) {
        autosaved_at_ = now;
        server_activity(ServerActivity::saving);
        (void)autosave_placement(*game_, *route_);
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
    return run_command(*game_, *route_, line, quit);
}

std::uint16_t ServerSession::port() const {
    return tcp_->port();
}

} // namespace openrts::server

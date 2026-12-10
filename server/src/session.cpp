#include <openrts/server/session.hpp>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <iostream>

#include <openrts/core/core.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/server/console.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::server {

using ui::tr;
using ui::trf;

std::unique_ptr<ServerSession> ServerSession::start(SessionSettings settings, std::string& error, std::vector<std::string>& lines) {
    if (settings.data.empty()) settings.data = core::find_user_data_directory();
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
    if (!s.tcp_->listen(settings.port, error, settings.local)) return nullptr;
    ServerOptions options;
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
    options.consoles = true;
    options.dispatcher_password = settings.dispatcher_password;
    options.discord_join = settings.discord_join;
    options.public_address = settings.public_address;
    options.max_players = settings.max_players;
    options.fast_positions = settings.fast_positions;
    options.server_runs_trains = settings.server_runs_trains;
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
    s.game_ = std::make_unique<GameServer>(*s.tcp_, options, route.network(), route.signals());
    s.game_->set_electrification(route.electrification());
    // The trains the server runs itself load their DLLs from the route's content.
    s.game_->set_content(&route.vfs(), route.route_path(), &route.route_database());
    {
        // The journal names the signals as the route database does.
        std::map<std::uint32_t, std::string> names;
        for (const auto& [name, item] : route.signal_names()) names.emplace(item, name);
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
    if (game_ && route_ && settings_.autosave_minutes > 0.0) (void)autosave_placement(*game_, *route_);
    if (game_ && route_ && game_->industry().changes() != industry_saved_) (void)save_industry(*game_, *route_);
    game_.reset();
    if (tcp_) tcp_->stop();
}

void ServerSession::step(const double now) {
    for (auto& event : tcp_->take_events()) {
        switch (event.kind) {
        case NetEvent::Kind::connected: game_->connected(event.connection, std::move(event.address)); break;
        case NetEvent::Kind::package: game_->received(event.connection, event.id, event.body); break;
        case NetEvent::Kind::closed: game_->closed(event.connection); break;
        }
    }
    game_->tick(now);
    if (settings_.autosave_minutes > 0.0 && now - autosaved_at_ >= settings_.autosave_minutes * 60.0) {
        autosaved_at_ = now;
        (void)autosave_placement(*game_, *route_);
    }
    // The industry's statistics written at most every 30 s while they change.
    if (game_->industry().changes() != industry_saved_ && now - industry_saved_at_ >= 30.0) {
        industry_saved_at_ = now;
        industry_saved_ = game_->industry().changes();
        if (const auto problem = save_industry(*game_, *route_); !problem.empty()) std::cout << problem << std::endl;
    }
}

std::string ServerSession::command(const std::string_view line, bool& quit) {
    return run_command(*game_, *route_, line, quit);
}

std::uint16_t ServerSession::port() const {
    return tcp_->port();
}

} // namespace openrts::server

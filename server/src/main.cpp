// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-server: the openRTS server, Legacy on (docs/server.md). rts1.exe
// and openRTS clients log in to it as to rts_server.exe; its console is the
// dispatcher's (type "help").
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <openrts/core/user_data.hpp>

#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_log.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/server/session.hpp>
#include <openrts/server/transport.hpp>
#include <openrts/ui/text.hpp>
#ifdef OPENRTS_SERVER_WINDOW
#include "server_window.hpp"
#endif
#include "relay_bridge.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace {

namespace fs = std::filesystem;
using namespace openrts;
// The console's lines in the interface language (ui/src/text_console.cpp).
using ui::tr;
using ui::trf;

std::atomic<bool> stop_requested = false;

void on_signal(int) { stop_requested = true; }

constexpr const char* usage =
    "usage: openrts-server [--route <folder>] [--root <RTS installation>] [--port 800]\n"
    "                      [--season spring|summer|autumn|winter] [--weather clear|snow|rain|storm] [--weather-dynamic] [--time HH:MM]\n"
    "                      [--no-admit] [--old-versions] [--data <folder>] [--dispatcher-password <text>]\n"
    "                      [--discord-join] [--public-address <host:port>] [--max-players <n>] [--autosave <minutes>]\n"
    "                      [--no-fast-positions] [--udp-positions] [--server-runs-trains] [--physical-air] [--no-derail] [--no-release-delay] [--tick-threads <n>|auto] [--no-voice] [--record-voice] [--no-tapes] [--run <seconds>] [--command \"<line>\"]... [--no-window]\n"
    "                      [--protocol 1|2] [--mod <id>]... [--no-mod-watch] [--mods-folder <folder>]\n"
    "                      [--silence-limit <seconds>] [--packet-dump-keep <n>] [--proxy-protocol <address>[,<address>...]]\n"
    "                      [--native-modules] [--native-module <sha256>]...\n"
    "                      [--signalling-line <file>] [--signalling-no-trainer] [--signalling-route]\n"
    "                      [--signalling-compare] [--signalling-lights openrts|map]\n"
    "  without --no-window (or --run) the server's window opens: its start form, then its map console;\n"
    "  --no-window runs it at the console (--route needed)\n"
    "  --data      where the server keeps its files (openRTS's user data folder by default)\n"
    "  --dispatcher-password  the dispatcher's console from another computer logs in with it\n"
    "              (none: only from this one)\n"
    "  --old-versions  openRTS and the dispatchers' АРМ older than this server are let in too (else refused, told the version)\n"
    "  --discord-join  openRTS players may be joined from their Discord profiles (\"Join\"),\n"
    "              at --public-address (else the address each one connected to)\n"
    "  --weather-dynamic  the openRTS dynamic weather from the start (docs/weather.md)\n"
    "  --max-players  places: a new player beyond so many is refused (0, as by default: no limit)\n"
    "  --no-fast-positions  openRTS players send their trains' positions as RTS, every 1.5 s, not 10 times a second\n"
    "  --server-runs-trains the server runs the trains it gives openRTS players (their physics and DLLs), the players\n"
    "                      at the controls as its helpers; by default each player's game runs its own (--client-runs-trains)\n"
    "  --physical-air       (experimental) the trains the server runs take the physical air: the pipe, the 395 and\n"
    "                      the cars' ВР 483, 292 and ЭВР 305 of parts (docs/pneumatics.md)\n"
    "  --no-release-delay   a route given up with a train at its signal is let go in 4 s, not in 3 min (shunting: 1 min)\n"
    "  --no-derail          no train the server runs comes off the rails (its own, TRAFFIC, nobody's cars), not on a\n"
    "                      curve too fast nor at a hard hit: for routes whose limits do not match their curves; a train\n"
    "                      a player's openRTS runs (the default, without --server-runs-trains) derails as before\n"
    "  --tick-threads <n>|auto  how many threads step the trains the server runs (their DLL hosts' exchanges and their\n"
    "                      physics): 1, one after another on the server's own thread (the default); auto, the computer's\n"
    "                      cores less one; the same game whatever the number (console: threads, ticks)\n"
    "  --udp-positions      experimental: those positions by UDP (the same port number) where it gets through\n"
    "  --no-voice           no voice between openRTS players and dispatchers (the text chat stays)\n"
    "  --protocol 1|2       the network protocol: 2, openRTS's protocol v2 (openRTS v0.72.0 and newer; the default);\n"
    "                      1, RTS's (older openRTS and RTS's programs). One game speaks one of them\n"
    "  --record-voice       each talk kept as an .opus file in <data>/voice_records/<the start>, with talks.csv\n"
    "  --no-tapes           the drivers' speed recorder tapes are not taken for decoding (else into <data>/tapes)\n"
    "  --packet-dump [file] every package in and out written from the start, into <data>/packet_dumps/<the start>.mpdump\n"
    "                      or that file (tools/mp-capture/mp_dump.py reads it; also the console's packets on|off)\n"
    "  --packet-dump-keep <n>  past 4 GiB the dump goes on in a new file (<first>_2.mpdump, ...) and keeps the newest n\n"
    "                      of its own, the oldest deleted (4 by default; 0: it stops at 4 GiB)\n"
    "  --silence-limit <s> a player from whom nothing came so long is let go (45 s by default, 10 to 600); his TCP\n"
    "                      silent 15 s while his UDP still comes: let go at once, his openRTS logs in again by itself\n"
    "                      (the talks' times); the players are told\n"
    "  --proxy-protocol <addresses>  the server stands behind a TCP proxy that sends the PROXY header (version 1 or 2):\n"
    "                      the players' own addresses are read from it, only on connections from these addresses\n"
    "                      (the proxy's, by commas), and required from them; off by default (docs/server.md)\n"
    "  --mod <id>  a script mod the server runs (docs/mods-api.md): MODS_OPENRTS/<id> (a folder or <id>.zip)\n"
    "              or a pack with that id; each --mod one, loaded after those it depends on (console: mods)\n"
    "  --no-mod-watch  a script mod whose files change is not reloaded by itself (by default it is; console: mod watch)\n"
    "  --mods-folder  the folder whose MODS_OPENRTS and PACKS the script mods come from (the RTS folder by default)\n"
    "  --native-modules  the mods' native modules (DLL) may be loaded: programs with full access to this computer (off by default);\n"
    "                    only from a mod in MODS_OPENRTS and only a file confirmed by its SHA-256 (console: mod native)\n"
    "  --native-module <sha256>  a native module's file confirmed (each key one; console: mod native allow <sha256>)\n"
    "  --signalling-line  a line's file for the dispatchers' consoles (openrts-arm --connect): a trainer's line with its own trains,\n"
    "              kept for the consoles that log in as dispatchers (arm-demo/sim-line.json5 beside openrts-arm is one; console: signalling)\n"
    "  --signalling-no-trainer  its faults, trains and time are the server's alone, not every console's\n"
    "  --signalling-route  the interlocking on the route itself (experimental, off by default): its stations' routes, switches and\n"
    "              signals kept by the server over the game's trains (docs/server.md; console: signalling)\n"
    "  --signalling-compare  with --signalling-route: what the route's own signals show beside what the interlocking shows, the\n"
    "              differences in a journal in <data>/signalling (it changes nothing; console: signalling compare)\n"
    "  --signalling-lights  with --signalling-route, on a map with zones in its signalling.json5 (docs/signalling-file.md): who lights\n"
    "              their signals, openRTS (the default) or the map's scripts (console: signalling lights)\n"
    "  --autosave  every train saved as the placement autosave so often (2 minutes by default, 0 never)\n"
    "              and at the stop; the last run's kept as autosave-previous\n"
    "                      [--relay <host:port> <room> <secret> <streams>] [--local] [--no-consoles]\n"
    "                      [--host-nick <nick> --host-token <token>]\n"
    "  --relay      a user-hosted room's outbound stream pool to the relay (docs/relay.md)\n"
    "  --local      listen on 127.0.0.1 only (a room hosted by this computer)\n"
    "  --no-consoles  take no dispatcher consoles (a user-hosted room's guests all come from 127.0.0.1)\n"
    "  --host-nick / --host-token  the room host's player: its dispatcher powers, logged in with the token\n"
    "  --run      stop after so many seconds (tests); --command runs a console line at start\n"
    "  players get their trains from the dispatcher at the server's console\n"
    "  the journal: <data>/server_logs/server_<date>_<time>.log, a crash's report in it and crash_<date>_<time>.dmp beside it\n"
    "  --crash-test access|exception|thread|stack|abort  crashes so on purpose (a check of the crash report);\n"
    "               window: the window's picture fails once the server is up (the server goes on)\n";

#ifdef _WIN32
std::string narrow(const std::wstring_view text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}
#endif

// The command line as UTF-8 (Windows passes argv in the ANSI code page:
// Russian path names came through broken).
std::vector<std::string> arguments(int argc, char** argv) {
#ifdef _WIN32
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        std::vector<std::string> out;
        for (int i = 1; i < count; ++i) out.push_back(narrow(wide[i]));
        LocalFree(wide);
        return out;
    }
#endif
    return {argv + 1, argv + argc};
}

// One console line as UTF-8; false at the end. A Windows console is read
// as UTF-16 (std::getline loses Russian there).
bool read_line(std::string& line) {
#ifdef _WIN32
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode)) {
        std::wstring wide;
        wchar_t c = 0;
        DWORD got = 0;
        for (;;) {
            if (!ReadConsoleW(in, &c, 1, &got, nullptr) || got == 0) return !wide.empty();
            if (c == L'\n') break;
            if (c != L'\r') wide.push_back(c);
        }
        line = narrow(wide);
        return true;
    }
#endif
    return static_cast<bool>(std::getline(std::cin, line));
}

// A crash on purpose (--crash-test): a check of the crash report.
#if defined(_MSC_VER)
#pragma optimize("", off)
#endif
int overflow_stack(const int depth) {
    volatile char filler[4096];
    filler[0] = static_cast<char>(depth);
    return overflow_stack(depth + 1) + filler[0];
}
#if defined(_MSC_VER)
#pragma optimize("", on)
#endif

[[noreturn]] void crash_test(const std::string& kind) {
    std::cout << "crash test: " << kind << std::endl;
    if (kind == "exception") throw std::runtime_error("the crash test's exception");
    if (kind == "thread") {
        std::thread([] { throw std::runtime_error("the crash test's exception in a thread"); }).join();
    } else if (kind == "stack") {
        std::cout << overflow_stack(0) << std::endl;
    } else if (kind == "abort") {
        std::abort();
    } else {
        volatile int* nowhere = nullptr;
        *nowhere = 1;
    }
    std::abort();
}

std::string stamp() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char text[16];
    std::strftime(text, sizeof text, "%H:%M:%S", &tm);
    return text;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    const auto args = arguments(argc, argv);
    fs::path root = fs::current_path();
    std::string route_name;
    std::uint16_t port = 800;
    std::uint8_t season = 1, weather = 0;
    bool weather_dynamic = false;
    double time_of_day = 12.0 * 3600.0;
    bool admit = true;
    bool old_versions = false; // --old-versions
    fs::path data;
    std::string dispatcher_password;
    bool root_given = false, port_given = false, password_given = false;
    bool discord_join = false;
    bool fast_positions = true;
    bool udp_positions = false;
    // Off by default again since 2026-12-23: the trains' DLLs run on the
    // server gave many bugs (v0.74.0 - 0.76.1 had it on).
    bool server_runs_trains = false;
    bool physical_air = false;
    bool derailment = true; // --no-derail: off
    bool release_delay = true; // --no-release-delay: off
    unsigned tick_threads = 1; // --tick-threads (0: auto)
    bool voice = true;
    bool record_voice = false;
    bool tapes = true;
    bool packet_dump = false;
    fs::path packet_dump_file;
    unsigned packet_dump_keep = 4; // --packet-dump-keep
    double silence_limit = 45.0;   // --silence-limit
    std::string proxy_protocol;    // --proxy-protocol
    std::string public_address;
    std::uint32_t max_players = 0;
    double autosave_minutes = 2.0;
    bool local_only = false;
    bool consoles = true;
    std::string host_nick;
    std::string host_token;
    std::string relay_address;
    std::string relay_room;
    std::string relay_secret;
    int relay_streams = 8;
    double run_for = -1.0;
    std::vector<std::string> commands;
    bool no_window = false;
    fs::path capture;          // the window's picture to this file (a check), then it closes
    double capture_at = 3.0;   // s after the start
    std::string crash_kind;    // --crash-test
    int protocol = 2;          // --protocol
    std::vector<std::string> mods; // --mod <id>, each
    bool mods_watch = true;        // --no-mod-watch: off
    bool native_modules = false;   // --native-modules
    std::vector<std::string> native_files; // --native-module <sha256>, each
    fs::path mods_folder;          // --mods-folder
    fs::path signalling_line;      // --signalling-line
    bool signalling_trainer = true; // --signalling-no-trainer: off
    bool signalling_route = false;  // --signalling-route
    bool signalling_compare = false; // --signalling-compare
    bool signalling_lights = true;   // --signalling-lights openrts|map
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& a = args[i];
        const bool has_value = i + 1 < args.size();
        if (a == "--route" && has_value) {
            route_name = args[++i];
        } else if (a == "--local") {
            local_only = true;
        } else if (a == "--no-consoles") {
            consoles = false;
        } else if (a == "--host-nick" && has_value) {
            host_nick = args[++i];
        } else if (a == "--host-token" && has_value) {
            host_token = args[++i];
        } else if (a == "--relay" && i + 4 < args.size()) {
            relay_address = args[++i];
            relay_room = args[++i];
            relay_secret = args[++i];
            relay_streams = std::clamp(std::stoi(args[++i]), 1, 32);
        } else if (a == "--root" && has_value) {
            const auto& text = args[++i];
            root = fs::path(std::u8string(text.begin(), text.end()));
            root_given = true;
        } else if (a == "--discord-join") {
            discord_join = true;
        } else if (a == "--no-fast-positions") {
            fast_positions = false;
        } else if (a == "--udp-positions") {
            udp_positions = true;
        } else if (a == "--protocol" && has_value) {
            const auto& value = args[++i];
            if (value != "1" && value != "2") {
                std::cerr << usage;
                return 2;
            }
            protocol = value == "1" ? 1 : 2;
        } else if (a == "--server-runs-trains") {
            server_runs_trains = true;
        } else if (a == "--client-runs-trains") { // the default again since 2026-12-23
            server_runs_trains = false;
        } else if (a == "--physical-air") {
            physical_air = true;
        } else if (a == "--no-release-delay") {
            release_delay = false;
        } else if (a == "--no-derail") {
            derailment = false;
        } else if (a == "--tick-threads" && has_value) {
            const std::string value = args[++i];
            if (value == "auto") {
                tick_threads = 0;
            } else if (!value.empty() && value.size() <= 2 && std::all_of(value.begin(), value.end(), [](const char c) { return c >= '0' && c <= '9'; }) &&
                       std::stoi(value) >= 1 && std::stoi(value) <= 64) {
                tick_threads = static_cast<unsigned>(std::stoi(value));
            } else {
                std::cerr << usage;
                return 2;
            }
        } else if (a == "--no-voice") {
            voice = false;
        } else if (a == "--record-voice") {
            record_voice = true;
        } else if (a == "--no-tapes") {
            tapes = false;
        } else if (a == "--packet-dump") {
            packet_dump = true;
            if (has_value && !args[i + 1].starts_with("--")) {
                const auto& text = args[++i];
                packet_dump_file = fs::path(std::u8string(text.begin(), text.end()));
            }
        } else if (a == "--packet-dump-keep" && has_value) {
            packet_dump_keep = static_cast<unsigned>(std::clamp(std::stoi(args[++i]), 0, 1000));
        } else if (a == "--proxy-protocol" && has_value) {
            proxy_protocol = args[++i];
        } else if (a == "--silence-limit" && has_value) {
            silence_limit = std::clamp(std::stod(args[++i]), 10.0, 600.0);
        } else if (a == "--public-address" && has_value) {
            public_address = args[++i];
        } else if (a == "--autosave" && has_value) {
            autosave_minutes = std::clamp(std::stod(args[++i]), 0.0, 24.0 * 60.0);
        } else if (a == "--max-players" && has_value) {
            max_players = static_cast<std::uint32_t>(std::clamp(std::stoi(args[++i]), 0, 65535));
        } else if (a == "--dispatcher-password" && has_value) {
            dispatcher_password = args[++i];
            password_given = true;
        } else if (a == "--data" && has_value) {
            const auto& text = args[++i];
            data = fs::path(std::u8string(text.begin(), text.end()));
        } else if (a == "--port" && has_value) {
            port = static_cast<std::uint16_t>(std::stoi(args[++i]));
            port_given = true;
        } else if (a == "--season" && has_value) {
            const auto s = server::parse_season(args[++i]);
            if (!s) {
                std::cerr << usage;
                return 2;
            }
            season = *s;
        } else if (a == "--weather" && has_value) {
            const auto w = server::parse_weather(args[++i]);
            if (!w) {
                std::cerr << usage;
                return 2;
            }
            weather = *w;
        } else if (a == "--weather-dynamic") {
            weather_dynamic = true;
        } else if (a == "--time" && has_value) {
            const auto t = server::parse_time_of_day(args[++i]);
            if (!t) {
                std::cerr << usage;
                return 2;
            }
            time_of_day = *t;
        } else if (a == "--no-admit") {
            admit = false;
        } else if (a == "--old-versions") {
            old_versions = true;
        } else if (a == "--run" && has_value) {
            run_for = std::stod(args[++i]);
        } else if (a == "--command" && has_value) {
            commands.push_back(args[++i]);
        } else if (a == "--no-window") {
            no_window = true;
        } else if (a == "--capture" && has_value) {
            const auto& text = args[++i];
            capture = fs::path(std::u8string(text.begin(), text.end()));
        } else if (a == "--capture-at" && has_value) {
            capture_at = std::stod(args[++i]);
        } else if (a == "--crash-test" && has_value) {
            crash_kind = args[++i];
        } else if (a == "--mod" && has_value) {
            mods.push_back(args[++i]);
        } else if (a == "--no-mod-watch") {
            mods_watch = false;
        } else if (a == "--native-modules") {
            native_modules = true;
        } else if (a == "--native-module" && has_value) {
            native_files.push_back(args[++i]);
        } else if (a == "--mods-folder" && has_value) {
            const auto& text = args[++i];
            mods_folder = fs::path(std::u8string(text.begin(), text.end()));
        } else if (a == "--signalling-line" && has_value) {
            const auto& text = args[++i];
            signalling_line = fs::path(std::u8string(text.begin(), text.end()));
        } else if (a == "--signalling-no-trainer") {
            signalling_trainer = false;
        } else if (a == "--signalling-route") {
            signalling_route = true;
        } else if (a == "--signalling-compare") {
            signalling_compare = true;
        } else if (a == "--signalling-lights" && has_value && (args[i + 1] == "map" || args[i + 1] == "openrts")) {
            signalling_lights = args[++i] == "openrts";
        } else {
            std::cerr << usage;
            return 2;
        }
    }
    server::SessionSettings settings{.root = root, .route = route_name, .data = data, .port = port, .season = season,
                                     .weather = weather, .weather_dynamic = weather_dynamic, .time_of_day = time_of_day, .admit = admit, .old_versions = old_versions, .local = local_only,
                                     .consoles = consoles, .host_nick = host_nick, .host_token = host_token,
                                     .dispatcher_password = dispatcher_password, .discord_join = discord_join,
                                     .public_address = public_address, .max_players = max_players,
                                     .fast_positions = fast_positions, .udp_positions = udp_positions, .server_runs_trains = server_runs_trains, .physical_air = physical_air, .derailment = derailment, .release_delay = release_delay, .tick_threads = tick_threads,
                                     .voice = voice, .record_voice = voice && record_voice, .tapes = tapes, .autosave_minutes = autosave_minutes,
                                     .packet_dump = packet_dump, .packet_dump_file = packet_dump_file,
                                     .packet_dump_keep = packet_dump_keep, .silence_limit = silence_limit, .protocol = protocol,
                                     .mods = mods, .mods_watch = mods_watch, .mods_folder = mods_folder,
                                     .native_modules = native_modules, .native_files = native_files,
                                     .signalling_line = signalling_line, .signalling_trainer = signalling_trainer,
                                     .signalling_route = signalling_route, .signalling_compare = signalling_compare};
    settings.proxy_protocol = proxy_protocol;
    settings.signalling_lights = signalling_lights;
    // The journal from the first line on, and the crash report into it
    // (server_log.hpp): testers 2026-12-12, the server fell with many players
    // and left no trace.
    if (server::open_server_log(data.empty() ? core::find_user_data_directory() : data)) {
        std::cout << trf("journal: %s", core::path_text(server::server_log_path()).c_str()) << std::endl;
    }
    server::server_log(trf("openRTS server %s started: %s", core::version_text().c_str(), server::shown_command_line(args).c_str()));
    server::server_log(trf("this computer: %u processors; memory %s", std::thread::hardware_concurrency(), server::process_status().c_str()));
    server::log_power_throttling();
    if (!crash_kind.empty() && crash_kind != "window") crash_test(crash_kind);
#ifdef OPENRTS_SERVER_WINDOW
    // The window (as rts_server.exe: its start form, then its map console),
    // unless the console is asked for or a test runs it.
    if (!no_window && run_for < 0.0) return server::run_server_window(settings, commands, capture, capture_at,
                                         {.root = root_given, .port = port_given, .password = password_given, .break_picture = crash_kind == "window"});
#endif
    if (route_name.empty()) {
        std::cerr << usage;
        return 2;
    }

    std::cout << trf("openRTS server %s: loading %s from %s", core::version_text().c_str(), route_name.c_str(), core::path_text(root).c_str())
              << std::endl;
    std::string error;
    std::vector<std::string> lines;
    auto session = server::ServerSession::start(settings, error, lines);
    for (const auto& line : lines) {
        std::cout << line << std::endl;
        server::server_log(line);
    }
    if (!session) {
        std::cerr << tr("error: ") << error << std::endl;
        server::server_log(tr("error: ") + error);
        return 1;
    }
    std::cout << tr("type \"help\" for the dispatcher's commands") << std::endl;

    std::unique_ptr<server::RelayBridge> relay_bridge;
    if (!relay_address.empty()) {
        relay_bridge = std::make_unique<server::RelayBridge>();
        relay_bridge->start({.relay_address = relay_address,
                             .room = relay_room,
                             .secret = relay_secret,
                             .local_port = session->port(),
                             .streams = relay_streams},
                            [](const std::string& line) {
                                std::cout << line << std::endl;
                                server::server_log(line);
                            });
        std::cout << trf("relay: %d streams to %s for room %s", relay_streams, relay_address.c_str(), relay_room.c_str()) << std::endl;
        server::server_log(trf("relay: %d streams to %s for room %s", relay_streams, relay_address.c_str(), relay_room.c_str()));
    }

    std::signal(SIGINT, on_signal);
    std::mutex lines_mutex;
    std::vector<std::string> typed_lines(commands.begin(), commands.end());
    // The console: lines typed at the server. Detached: std::getline blocks.
    std::thread([&lines_mutex, &typed_lines] {
        std::string line;
        while (read_line(line)) {
            std::lock_guard lock(lines_mutex);
            typed_lines.push_back(line);
        }
    }).detach();

    const auto start = std::chrono::steady_clock::now();
    bool quit = false;
    while (!quit && !stop_requested) {
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (run_for >= 0.0 && now >= run_for) break;
        std::vector<std::string> typed;
        {
            std::lock_guard lock(lines_mutex);
            typed.swap(typed_lines);
        }
        for (const auto& line : typed) {
            server::server_log("> " + line);
            const auto answer = session->command(line, quit);
            if (!answer.empty()) {
                std::cout << answer << (answer.back() == '\n' ? "" : "\n") << std::flush;
                server::server_log(answer);
            }
        }
        session->step(now);
        for (const auto& line : session->game().take_log()) std::cout << stamp() << ' ' << line << std::endl;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (relay_bridge) relay_bridge->stop();
    session.reset();
    std::cout << tr("server stopped") << std::endl;
    return 0;
}

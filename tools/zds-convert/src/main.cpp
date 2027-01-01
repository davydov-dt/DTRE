// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-zds-convert: ZDSimulator routes for RTS / openRTS.
//
//   openrts-zds-convert
//       The window (gui.hpp): the route, the RTS folder, the sky, the place
//       and where the route goes, chosen with the mouse.
//   openrts-zds-convert --list
//       ZDSimulator as Steam installed it and the routes in it and in its
//       Workshop items.
//   openrts-zds-convert <route name | route folder> [--out <folder>] [--language Russian] [--dump <file>]
//       Stage 1: reads the route, lays out its main and side tracks, its
//       signals and stations, says what it found, and draws the scheme
//       (<out>/<route>-scheme.svg) to check by eye.
//   ... --rts <ROUTES folder> [--route-id <name>] [--env-from <RTS route folder>]
//       [--signals-from <RTS route folder> | --no-signals]
//       [--place kyiv|europe|moscow | --lat <deg> --lon <deg>]
//       Stage 2a: also writes the route there as an RTS route: its main
//       tracks (track database, the route's tsection.dat, dynamic track in
//       the world files), its route file and a path a main track. The
//       folder: a mod folder's ROUTES (openRTS mounts it with --mount; the
//       window's choice, <RTS>/MODS_OPENRTS/zds_routes/ROUTES, is listed in
//       openrts.ini), or an RTS installation's own. --env-from: an installed
//       RTS route whose sky and weather (ENVFILES) the route takes; --place
//       or --lat/--lon: where on the MSTS map (location.hpp; Kyiv when not
//       given). --signals-from: the RTS route whose signal set the signals
//       take (Kuban_RTS beside the --env-from route when not given).
//       --no-scenery: the track only (RTS's dynamic track draws it), a quick
//       check of the track, its items and the electrification.
//       --no-winter: without ZDS's winter images (TEXTURES/SNOW), the
//       objects as in summer all year.
//
// Only routes Steam installed for this account (the game's own folder, its
// DLC, its Workshop items) are read; the converter hands nothing on.
//
// Exit code 0: done; 1: the route could not be read; 2: no ZDSimulator from
// Steam or the route is not one of it.

#include <exception>
#include <algorithm>
#include <cstdint>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <openrts/formats/zds_route.hpp>

#include "convert.hpp"
#include "signal_set.hpp"
#include "scenery.hpp"
#include "layout.hpp"
#include "location.hpp"
#include "steam.hpp"
#ifdef OPENRTS_ZDS_WINDOW
#include "gui.hpp"
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;
using namespace openrts;

namespace {

[[nodiscard]] std::vector<std::string> arguments(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    // The C runtime's argv is in the ANSI code page: a Cyrillic route name
    // would not match. The wide command line as UTF-8.
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i) {
            const int length = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string text(static_cast<std::size_t>((std::max)(length, 1)), '\0');
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), length, nullptr, nullptr);
            text.resize(text.empty() ? 0 : text.size() - 1);
            out.push_back(std::move(text));
        }
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 1; i < argc; ++i) out.emplace_back(argv[i]);
    return out;
}

[[nodiscard]] fs::path utf8_path(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

[[nodiscard]] std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

void usage() {
    std::cerr << "openrts-zds-convert --list\n"
                 "openrts-zds-convert <route name | route folder> [--out <folder>] [--language Russian] [--dump <file>]\n"
                 "                    [--rts <ROUTES folder> [--route-id <name>] [--env-from <RTS route folder>]\n"
                 "                     [--signals-from <RTS route folder> | --no-signals]\n"
                 "                     [--place kyiv|europe|moscow | --lat <degrees> --lon <degrees>] [--no-shared] [--no-scenery]\n"
                 "                     [--no-winter]]\n"
                 "openrts-zds-convert --game-content --rts <ROUTES folder> [--no-winter]\n";
}

#ifdef _WIN32
// The window's log (testers 2026-12-02: the converter closed at once, its
// console gone with nothing to read): what it prints, from the start to the
// conversion's end, in openrts-zds-convert.log beside the exe (else in
// %TEMP%), and a crash's code and place in it.
LONG WINAPI log_crash(EXCEPTION_POINTERS* info) {
    HMODULE module = nullptr;
    const auto* address = info->ExceptionRecord->ExceptionAddress;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(address), &module);
    wchar_t name[MAX_PATH]{};
    if (module) GetModuleFileNameW(module, name, MAX_PATH);
    std::fprintf(stdout, "CRASH: exception 0x%08lX at %p (%ls + 0x%llX)\n", info->ExceptionRecord->ExceptionCode, address, name,
                 static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(address) - reinterpret_cast<std::uintptr_t>(module)));
    std::fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

void start_log() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe;
    path = path.substr(0, path.find_last_of(L"\\/") + 1) + L"openrts-zds-convert.log";
    FILE* f = nullptr;
    if (_wfreopen_s(&f, path.c_str(), L"w", stdout) != 0) {
        wchar_t temp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, temp);
        path = std::wstring(temp) + L"openrts-zds-convert.log";
        if (_wfreopen_s(&f, path.c_str(), L"w", stdout) != 0) return;
    }
    FILE* e = nullptr;
    _wfreopen_s(&e, path.c_str(), L"a", stderr);
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::cout.clear();
    std::cerr.clear();
    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::printf("openrts-zds-convert %04u-%02u-%02u %02u:%02u:%02u\n", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    SetUnhandledExceptionFilter(log_crash);
    // A C++ exception nobody caught: its text, not only 0xE06D7363.
    std::set_terminate([] {
        try {
            if (const auto e = std::current_exception()) std::rethrow_exception(e);
            std::fputs("CRASH: terminate without an exception\n", stdout);
        } catch (const std::exception& e) {
            std::fprintf(stdout, "CRASH: exception: %s\n", e.what());
        } catch (...) {
            std::fputs("CRASH: an unknown exception\n", stdout);
        }
        std::fflush(stdout);
        std::abort();
    });
}
#endif

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const auto args = arguments(argc, argv);
#ifdef OPENRTS_ZDS_WINDOW
    // No arguments: the window. Started from Explorer (the console is this
    // program's alone), its console goes away.
    if (args.empty() || (args.size() == 2 && args[0] == "--window-capture")) {
#ifdef _WIN32
        DWORD processes[2]{};
        if (args.empty() && GetConsoleProcessList(processes, 2) == 1) FreeConsole();
        start_log();
#endif
        return zds::run_window(args.empty() ? nullptr : args[1].c_str());
    }
#endif
    if (args.empty()) {
        usage();
        return 2;
    }
    std::string why;
    const auto install = zds::find_zds(why);
    if (!install) {
        std::cerr << "zds-convert: " << why << "\n"
                  << "zds-convert: the converter reads only ZDSimulator routes Steam installed for this account.\n";
        return 2;
    }
    std::cout << "ZDSimulator: " << install->game.string() << " (Steam build " << install->build_id << ", " << install->dlc.size()
              << " DLC installed)\n";
    const auto routes = zds::zds_routes(*install);
    // The game's library alone, into ZDS_General of a ROUTES folder (the
    // routes made for openRTS then mount it).
    if (args.front() == "--game-content") {
        fs::path folder;
        bool winter = true;
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (args[i] == "--rts" && i + 1 < args.size()) folder = utf8_path(args[i + 1]);
            else if (args[i] == "--no-winter") winter = false;
        }
        if (folder.empty()) {
            usage();
            return 2;
        }
        const auto made = zds::convert_general_content({.game_folder = install->game, .routes_folder = folder, .steam_build = install->build_id, .winter = winter});
        if (!made.ok()) {
            std::cerr << "zds-convert: " << made.error << "\n";
            return 1;
        }
        std::cout << "game content: " << (folder / zds::general_route_id).string() << ": " << made.objects << " types, " << made.shapes
                  << " shapes, " << made.textures << " textures, " << made.night_textures << " night and " << made.winter_textures << " winter ones (" << made.source_bytes / 1048576
                  << " MB of images in " << made.ace_bytes / 1048576 << " MB), " << made.lamps << " lamps\n";
        for (const auto& note : made.notes) std::cout << "  " << note << "\n";
        return 0;
    }
    if (args.front() == "--list") {
        for (const auto& r : routes) {
            std::cout << "  " << r.name;
            if (!r.workshop_item.empty()) std::cout << "  (Workshop item " << r.workshop_item << ")";
            std::cout << "\n";
        }
        if (routes.empty()) std::cout << "  no routes\n";
        return 0;
    }
    fs::path out_folder;
    fs::path dump;
    fs::path rts_routes;
    std::string route_id;
    fs::path environment_from;
    fs::path signals_from;
    bool no_signals = false;
    std::string place = "kyiv";
    std::optional<double> latitude, longitude;
    std::string language = "Russian";
    bool shared = true;
    bool scenery = true;
    bool winter = true;
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--out" && i + 1 < args.size()) out_folder = utf8_path(args[++i]);
        else if (args[i] == "--language" && i + 1 < args.size()) language = args[++i];
        else if (args[i] == "--dump" && i + 1 < args.size()) dump = utf8_path(args[++i]);
        else if (args[i] == "--rts" && i + 1 < args.size()) rts_routes = utf8_path(args[++i]);
        else if (args[i] == "--route-id" && i + 1 < args.size()) route_id = args[++i];
        else if (args[i] == "--env-from" && i + 1 < args.size()) environment_from = utf8_path(args[++i]);
        else if (args[i] == "--signals-from" && i + 1 < args.size()) signals_from = utf8_path(args[++i]);
        else if (args[i] == "--no-signals") no_signals = true;
        else if (args[i] == "--place" && i + 1 < args.size()) place = args[++i];
        else if (args[i] == "--lat" && i + 1 < args.size()) latitude = std::atof(args[++i].c_str());
        else if (args[i] == "--lon" && i + 1 < args.size()) longitude = std::atof(args[++i].c_str());
        else if (args[i] == "--no-shared") shared = false;
        else if (args[i] == "--no-scenery") scenery = false;
        else if (args[i] == "--no-winter") winter = false;
        else {
            usage();
            return 2;
        }
    }
    // A folder, else a route's name.
    std::optional<zds::RouteSource> source;
    const auto given = utf8_path(args.front());
    std::error_code ec;
    if (fs::is_directory(given, ec)) {
        source = zds::accepted_route(*install, given, why);
    } else {
        for (const auto& r : routes) {
            if (lower(r.name) == lower(args.front())) {
                source = r;
                break;
            }
        }
        if (!source) why = "no route \"" + args.front() + "\" in ZDSimulator's routes or its Workshop items (--list shows them)";
    }
    if (!source) {
        std::cerr << "zds-convert: " << why << "\n";
        return 2;
    }
    const auto route = formats::load_zds_route(source->folder, language);
    if (!route.ok()) {
        std::cerr << "zds-convert: " << source->folder.string() << ": " << route.error << "\n";
        return 1;
    }
    std::cout << "route " << route.name << (source->workshop_item.empty() ? "" : " (Workshop item " + source->workshop_item + ")") << "\n";
    const auto layout = zds::lay_out(route);
    for (int t = 0; t < 2; ++t) {
        std::cout << "  track " << t + 1 << ": " << route.tracks[static_cast<std::size_t>(t)].size() << " elements, "
                  << static_cast<long long>(layout.length[static_cast<std::size_t>(t)]) << " m, " << route.branches[static_cast<std::size_t>(t)].size()
                  << " side tracks, " << route.signals[static_cast<std::size_t>(t)].size() << " signals, "
                  << route.speeds[static_cast<std::size_t>(t)].size() << " speed limits\n";
    }
    std::map<std::string, int> types;
    for (int t = 0; t < 2; ++t)
        for (const auto& s : route.signals[static_cast<std::size_t>(t)]) ++types[s.type];
    std::cout << "  signal types:";
    for (const auto& [type, count] : types) std::cout << " " << type << " " << count;
    std::size_t shunting = 0;
    for (int t = 0; t < 2; ++t)
        for (const auto& b : route.branches[static_cast<std::size_t>(t)]) shunting += b.shunting.size();
    std::cout << "\n  shunting signals of side tracks (sh_sig): " << shunting;
    std::cout << "\n  stations: " << route.stations.size() << "\n";
    for (const auto& s : route.stations)
        std::cout << "    " << s.name << " (track 1 element " << s.forward + 1 << (s.stop ? ", stopping point" : "") << ")\n";
    int wrong_line = 0;
    for (const auto& b : layout.branches) wrong_line += b.over_other_main ? 1 : 0;
    std::cout << "  side tracks over the other main track (wrong-line runs, crossovers): " << wrong_line << "\n";
    if (!route.warnings.empty()) {
        std::cout << "  " << route.warnings.size() << " warnings:\n";
        for (std::size_t i = 0; i < route.warnings.size() && i < 12; ++i) std::cout << "    " << route.warnings[i] << "\n";
    }
    if (out_folder.empty()) out_folder = fs::current_path() / (route.name + "-zds");
    fs::create_directories(out_folder, ec);
    const auto scheme = out_folder / (route.name + "-scheme.svg");
    if (!zds::write_scheme(layout, scheme, route.name)) {
        std::cerr << "zds-convert: could not write " << scheme.string() << "\n";
        return 1;
    }
    std::cout << "scheme: " << scheme.string() << "\n";
    // What it was made from: a network game needs everyone's route made from
    // the same ZDS build.
    {
        std::ofstream source_file(out_folder / (route.name + "-source.txt"), std::ios::binary);
        source_file << "route " << route.name << "\nsteam-app " << zds::zds_app_id << "\nsteam-build " << install->build_id << "\n";
        if (!source->workshop_item.empty()) source_file << "workshop-item " << source->workshop_item << "\n";
    }
    if (!dump.empty() && !zds::write_dump(layout, dump)) {
        std::cerr << "zds-convert: could not write " << dump.string() << "\n";
        return 1;
    }
    if (!rts_routes.empty()) {
        zds::ConvertRequest request;
        request.source = *source;
        request.language = language;
        request.steam_build = install->build_id;
        request.game_folder = install->game;
        request.routes_folder = rts_routes;
        request.route_id = route_id.empty() ? zds::default_route_id(route.name) : route_id;
        request.name = route.name + " (ZDS)";
        request.environment_from = environment_from;
        // The signals: given, else the set of the RTS installation the sky
        // came from (its ROUTES' Kuban_RTS).
        request.signals = !no_signals;
        if (!no_signals) {
            request.signals_from = signals_from;
            if (request.signals_from.empty() && !environment_from.empty())
                request.signals_from = zds::default_signal_route(environment_from.parent_path().parent_path());
        }
        request.shared_library = shared;
        request.scenery = scenery;
        request.winter_textures = winter;
        std::optional<zds::Tile> origin;
        if (latitude && longitude) {
            origin = zds::msts_tile(*latitude, *longitude);
            char text[64];
            std::snprintf(text, sizeof text, "%.4f, %.4f", *latitude, *longitude);
            request.place = text;
        } else if (const auto* known = zds::find_place(place)) {
            origin = zds::msts_tile(known->latitude, known->longitude);
            request.place = known->key;
        }
        if (!origin) {
            std::cerr << "zds-convert: the place is not on the MSTS map (--place kyiv|europe|moscow, or --lat and --lon)\n";
            return 2;
        }
        request.origin = *origin;
        const auto converted = zds::convert(request);
        if (!converted.ok()) {
            std::cerr << "zds-convert: " << converted.error << "\n";
            return 1;
        }
        std::cout << "RTS route: " << converted.folder.string() << " (MSTS tile " << origin->x << " " << origin->z << ")\n";
        for (const auto& line : converted.lines) std::cout << "  " << line << "\n";
        if (!converted.texture_report.empty()) {
            std::ofstream report(out_folder / (route.name + "-textures.txt"), std::ios::binary);
            for (const auto& line : converted.texture_report) report << line << "\n";
        }
    }
    return 0;
}

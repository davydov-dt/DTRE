#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <thread>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/assets.hpp>
#include <openrts/renderer/renderer.hpp>

#include "log_console.hpp"
#include "exit_codes.hpp"
#include "frame_limiter.hpp"
#include "ui_text.hpp"

#ifdef OPENRTS_HAS_WGPU
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/activity.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/environment.hpp>
#include <openrts/net/connection.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>
#include <openrts/renderer/shader_directory.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <openrts/renderer/webgpu_texture.hpp>

#include "crash_report.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif
#include "debug_view.hpp"
#include "viewer_scene.hpp"
#include "viewer_state.hpp"
#include "window_viewer.hpp"
#endif

namespace {

void print_banner() {
    // The version first: a player's log says which build wrote it.
    std::cout << "openRTS " << openrts::core::version_text() << '\n'
              << "assets: " << openrts::assets::module_name() << '\n'
              << "renderer backend: " << openrts::renderer::backend_name() << '\n';
}

#ifdef OPENRTS_HAS_WGPU
namespace exit_code = openrts::viewer::exit_code;

// `--ace <file>`: decodes the texture and uploads it to a headless device.
int run_ace_upload_check(const std::string_view file) {
    const auto image = openrts::formats::decode_structured_ace_rgba_path(file);
    if (!image.ok()) {
        std::cerr << "ACE decode failed: " << image.error << '\n';
        return exit_code::content_failed;
    }

    auto context = openrts::renderer::create_headless_wgpu_device();
    if (!context.ok()) {
        std::cerr << "WebGPU device failed: " << context.error << '\n';
        return exit_code::device_failed;
    }

    const auto texture = openrts::renderer::upload_rgba8_texture(
        context.context.device(),
        {.width = image.image->width, .height = image.image->height, .pixels = &image.image->pixels});
    if (!texture.ok()) {
        std::cerr << "WebGPU texture upload failed: " << texture.error << '\n';
        return exit_code::upload_failed;
    }

    std::cout << "uploaded RGBA8 texture: " << image.image->width << 'x' << image.image->height << '\n';
    return exit_code::success;
}

namespace fs = std::filesystem;
using openrts::core::VirtualPath;
using openrts::viewer::tr;
using openrts::viewer::trf;

// The installation and the content path a command-line path refers to:
// an existing file or folder inside an installation, or (with --root) a
// virtual path such as `ROUTES/Kuban_RTS` that may live only in a pack.
struct ContentTarget {
    fs::path root;
    VirtualPath path;
    bool installation = true;
};

[[nodiscard]] std::optional<ContentTarget> locate(const std::string_view argument, const std::optional<fs::path>& root,
                                                  const std::string_view default_folder) {
    const fs::path given{std::u8string(argument.begin(), argument.end())};
    std::error_code error;
    if (fs::exists(given, error)) {
        const auto absolute = fs::weakly_canonical(fs::absolute(given, error), error);
        const auto installation = root ? std::optional<fs::path>(fs::weakly_canonical(*root, error))
                                       : openrts::core::find_installation_root(absolute);
        if (installation) {
            const auto relative = absolute.lexically_relative(*installation);
            if (auto path = VirtualPath::from_filesystem(relative); path && !relative.empty() && *relative.begin() != "..") {
                return ContentTarget{*installation, std::move(*path)};
            }
        }
        // A loose file outside any installation: its grandparent becomes the
        // root, so `..\TEXTURES` references still resolve.
        const auto base = absolute.parent_path().parent_path();
        const auto path = VirtualPath::from_filesystem(absolute.lexically_relative(base));
        if (!path) return std::nullopt;
        return ContentTarget{base, *path, false};
    }
    if (!root) return std::nullopt;
    auto path = VirtualPath::parse(argument);
    if (!path) return std::nullopt;
    if (path->str().find('/') == std::string::npos) path = VirtualPath::parse(std::string(default_folder) + "/" + path->str());
    return ContentTarget{*root, *path};
}

// `--window --shape <file.s>` or `--window --route <route folder | name>`,
// followed by optional `--root <installation>`, `--mount <zip|folder>` (an
// extra mod-layer source), `--no-hot-reload`, `--consist <name>` and `--path <name>` (a train to drive, on a
// route path start, or by Track control), `--track-control` (open the
// Track control window at start), (
// the route start), `--experimental`, `--backend auto|vulkan|dx12|opengl`, `--reshade-depth on|off`, `--situation <name|file>`, `--spawn cab|car|above`, `--realistic-air` (every train on the openRTS realistic air), `--no-vsync`, `--no-batching`, `--msaa 1|2|4|8` (default 4; 2 and 8 where the video card takes them, else 4), `--no-sound`, `--no-discord` (nothing in the Discord profile), `--sound-offline`, `--volume <0..1>` (default 0.5),
// `--time HH:MM[:SS]`, `--speed <multiplier>`, `--paused` (start paused),
// `--window-mode windowed|borderless|fullscreen`, `--shader-dir <folder>`
// (the renderer's WGSL read from there, docs/shaders.md),
// `--season spring|summer|autumn|winter` and `--weather clear|snow|rain|storm`.
// A step of joining a server for the start menu (game/src/launcher.cpp reads
// openrts.log): one line "status: <word> [detail]".
void report_status(const std::string_view what) { std::cout << "status: " << what << std::endl; }

// Logs in to an RTS server as a player (docs/net.md, "Observer"). The reply
// names the route, its season and weather. Nothing on failure, said on the
// console and in a status line.
std::optional<openrts::net::LoginReply> login_server(openrts::net::RtsConnection& connection, const std::string& address,
                                                     const std::string& nick, const bool console) {
    namespace net = openrts::net;
    report_status("connecting " + address);
    const auto login = connection.connect(address, net::from_utf8(nick), 10000, console);
    if (!login.ok()) {
        std::cerr << trf("Server %s: %s", address.c_str(), login.error.c_str());
        std::string why = "unreachable";
        switch (login.refused) {
        case 0: break;
        case 0x4701: std::cerr << tr(" (the nickname is in use)"); why = "refused nick"; break;
        case 0x4702:
            std::cerr << (console ? tr(" (a dispatcher from another computer: the server has no dispatcher password, or not this nick)")
                                  : tr(" (the server takes no new players)"));
            why = console ? "refused console" : "refused full";
            break;
        case 0x4707: std::cerr << tr(" (a wrong dispatcher password)"); why = "refused password"; break;
        case 0x4705: std::cerr << tr(" (not protocol 101)"); why = "refused version"; break;
        default: {
            std::cerr << trf(" (code 0x%x)", static_cast<unsigned>(login.refused));
            char code[16];
            std::snprintf(code, sizeof code, "0x%04X", static_cast<unsigned>(login.refused));
            why = std::string("refused ") + code;
            break;
        }
        }
        // The line ends before the status line (one file for both).
        std::cerr << std::endl;
        report_status(why);
        return std::nullopt;
    }
    const auto& reply = *login.reply;
    std::cout << trf("net: logged in to %s as %s; route %s; season %d, weather %d; %s", address.c_str(), nick.c_str(),
                     net::to_utf8(reply.route).c_str(), int(reply.season), int(reply.weather), net::to_utf8(reply.description).c_str())
              << std::endl;
    return reply;
}

// After the login: the wait for a train the dispatcher assigns (the server
// sends the world only then: 0x44ECAC), then the startup snapshot. Packages
// after its end go to `early`. Nothing on failure, said on the console and
// in a status line.
std::optional<openrts::net::Bytes> wait_for_world(openrts::net::RtsConnection& connection, const std::string& address,
                                                  const std::string& nick, const std::string& route,
                                                  std::vector<openrts::net::ReceivedPackage>& early, const bool console) {
    namespace net = openrts::net;
    bool asked = false;
    // As RTS: an openRTS player waits for the dispatcher's train unless the
    // command line asked otherwise (--mp-no-train); our menu does not pass it.
    const bool without_train = false;
    if (console) {
        // The dispatcher's console needs no train: the world at once.
        std::cout << tr("net: the dispatcher's console; asking for the world") << std::endl;
        report_status("loading");
        connection.send(net::id(net::Package::snapshot), {});
        asked = true;
    } else {
        std::cout << trf("net: waiting for a train: assign one to %s on the dispatcher console", nick.c_str()) << std::endl;
        report_status("waiting " + route);
        // An openRTS server answers it and lets an openRTS player in without
        // a train (docs/net.md, "Players and helpers"); rts_server.exe leaves it.
        connection.send(net::id(net::Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
    }

    bool collecting = false;
    bool done = false;
    net::WireWriter world;
    const auto started = std::chrono::steady_clock::now();
    while (!done) {
        for (auto& package : connection.receive()) {
            if (done) {
                early.push_back(std::move(package));
                continue;
            }
            if (package.id == net::id(net::Package::server_down)) {
                std::cerr << trf("Server %s closed the connection", address.c_str()) << std::endl;
                report_status("closed");
                return std::nullopt;
            }
            // The chat's lines while waiting (its history, the dispatcher's
            // word) go on to the game's chat; the voice waits for the world.
            if (package.id == net::id(net::Package::openrts_chat)) {
                if (early.size() < 200) early.push_back(std::move(package));
                continue;
            }
            if (package.id == net::id(net::Package::openrts_voice)) continue;
            // An openRTS server lets an openRTS player in without a train;
            // only when asked (--mp-no-train): as RTS, the player waits for
            // the dispatcher's train (testers 2026-11-21).
            if (!asked && without_train && package.id == net::id(net::Package::openrts_hello)) {
                std::cout << tr("net: an openRTS server: into the world without a train (the dispatcher may give one, a player may take you as his helper)")
                          << std::endl;
                report_status("loading");
                connection.send(net::id(net::Package::snapshot), {});
                asked = true;
                continue;
            }
            if (!asked) {
                const auto assign = package.id == net::id(net::Package::train_assign)
                                        ? net::decode_train_assign(package.body)
                                        : std::nullopt;
                if (assign && assign->assign.mine) {
                    std::cout << trf("net: train %u assigned; asking for the world", assign->train) << std::endl;
                    report_status("loading");
                    connection.send(net::id(net::Package::snapshot), {});
                    asked = true;
                }
                // A train the server runs given to us (docs/car-architecture.md
                // step 5 part 6): at its controls as the server's helper; the
                // note goes on to the session with the world.
                // An owner of a train (docs/train-owners.md): its world too,
                // at its controls or waiting for its openRTS.
                if (package.id == net::id(net::Package::helper)) {
                    if (const auto note = net::decode_helper_note(package.body);
                        note && note->kind == net::HelperKind::helping &&
                        (note->value == static_cast<std::uint8_t>(net::HelperState::helping) ||
                         note->value == static_cast<std::uint8_t>(net::HelperState::owner) ||
                         note->value == static_cast<std::uint8_t>(net::HelperState::owner_away))) {
                        std::cout << (note->value == static_cast<std::uint8_t>(net::HelperState::helping)
                                          ? trf("net: train %u given to us, run by the server; asking for the world", note->train)
                                          : trf("net: train %u is ours with others; asking for the world", note->train))
                                  << std::endl;
                        report_status("loading");
                        connection.send(net::id(net::Package::snapshot), {});
                        asked = true;
                        early.push_back(std::move(package));
                    }
                }
                continue;
            }
            if (package.id == net::id(net::Package::snapshot_again)) {
                std::cerr << trf("Server %s will not send the world (0x4703)", address.c_str()) << std::endl;
                report_status("no-world");
                return std::nullopt;
            }
            if (package.id == net::id(net::Package::login) && package.body.empty()) collecting = true;
            if (!collecting) continue;
            world.frame(package.id, package.body);
            if (package.id == net::id(net::Package::snapshot)) done = true;
        }
        if (done) break;
        if (std::chrono::steady_clock::now() - started > std::chrono::minutes(30)) {
            std::cerr << trf("Server %s: no train assigned in 30 minutes", address.c_str()) << std::endl;
            report_status("timeout");
            return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return world.take();
}

int run_window(std::string_view mode, std::string_view path, const std::vector<std::string_view>& flags) {
    openrts::viewer::apply_settings_defaults();
    // The interface language chosen last time (Russian by default): the
    // log's lines from here on are in it.
    openrts::viewer::set_ui_language(openrts::viewer::remembered("language").value_or("ru") == "en" ? openrts::viewer::UiLanguage::english
                                                                                                     : openrts::viewer::UiLanguage::russian);
    openrts::viewer::WindowOptions options;
    // The volume last set (viewer panel or the start menu); --volume overrides it.
    if (const auto volume = openrts::viewer::remembered("volume")) {
        try {
            options.sound_volume = std::clamp(std::stof(*volume), 0.0f, 1.0f);
        } catch (...) {
        }
    }
    options.title = "DTRE " + openrts::core::version_text();
    // --view first: it sets what to open and the conditions; later flags win.
    std::string view_mode;
    std::string view_content;
    std::filesystem::path view_save;
    for (std::size_t i = 0; i + 1 < flags.size(); ++i) {
        if (flags[i] != "--view") continue;
        std::string error;
        const auto file = openrts::viewer::resolve_debug_view(std::string(flags[i + 1]));
        auto view = openrts::viewer::load_debug_view(file, error);
        if (!view) {
            std::cerr << trf("Debug view: %s", error.c_str()) << '\n';
            return exit_code::content_failed;
        }
        std::cout << trf("debug view: %s", openrts::core::path_text(file).c_str()) << '\n';
        options.time_of_day = view->time_of_day;
        options.time_speed = 0.0f;
        options.season = static_cast<openrts::renderer::rts::Season>(view->season);
        options.weather = view->weather == 3 ? openrts::renderer::rts::Weather::rain : static_cast<openrts::renderer::rts::Weather>(view->weather);
        options.storm = view->weather == 3;
        if (view->experimental) options.shading = openrts::renderer::ShadingPath::experimental;
        if (mode == "--view") {
            view_mode = "--" + view->mode;
            view_content = view->content;
        }
        // Its saved game (a train in it), beside it: started from.
        if (!view->save.empty()) view_save = file.parent_path() / std::filesystem::path(std::u8string(view->save.begin(), view->save.end()));
        options.view = std::move(view);
    }
    if (mode == "--view") {
        if (!options.view) return exit_code::content_failed;
        mode = view_mode;
        path = view_content;
    }
    std::optional<fs::path> root;
    std::vector<fs::path> mounts;
    bool hot_reload = true;
    std::string consist;
    std::string train_path;
    bool track_control = false;
    int start_state = -1;
    bool start_chocks = false; // --chocks: the player's train on chocks when its consist has none
    std::filesystem::path situation; // --situation
    int start_view = 0;              // --spawn
    bool realistic_air = false;      // --realistic-air
    std::string save_situation;      // --save-situation
    std::filesystem::path mp_snapshot; // --mp-snapshot
    std::string mp_connect;          // --mp-connect host:port
    std::string mp_nick = "DTRE"; // --mp-nick
    bool mp_console = false;         // --mp-console: as the dispatcher's console
    std::filesystem::path mp_save;   // --mp-save-snapshot: the snapshot the server sent
    bool time_given = false;         // --time wins over a snapshot's time
    bool fps_given = false;          // --fps-limit wins over the remembered one (not remembered)
    bool season_given = false;       // --season / --weather win over the server's
    bool weather_given = false;
    std::string activity_name;       // --activity: an RTS scenario of the route (RTS_ACT)
    std::filesystem::path load_game; // --load: a saved game to start from (docs/saves.md)
    for (std::size_t i = 0; i < flags.size(); ++i) {
        const bool has_value = i + 1 < flags.size();
        if (flags[i] == "--view" && has_value) {
            ++i;
        } else if (flags[i] == "--root" && has_value) {
            const auto value = flags[++i];
            root = fs::path(std::u8string(value.begin(), value.end()));
        } else if (flags[i] == "--mount" && has_value) {
            const auto value = flags[++i];
            mounts.emplace_back(std::u8string(value.begin(), value.end()));
        } else if (flags[i] == "--no-hot-reload") {
            hot_reload = false;
        } else if (flags[i] == "--consist" && has_value) {
            consist = std::string(flags[++i]);
        } else if (flags[i] == "--path" && has_value) {
            train_path = flags[++i];
        } else if (flags[i] == "--start" && has_value) {
            // The DLLs' start state, as an activity's TrainState.
            const auto& value = flags[++i];
            start_state = value == "cold" ? 0 : value == "on" ? 1 : -1;
        } else if (flags[i] == "--chocks") {
            start_chocks = true;
        } else if (flags[i] == "--activity" && has_value) {
            activity_name = std::string(flags[++i]);
        } else if (flags[i] == "--load" && has_value) {
            const auto value = flags[++i];
            load_game = std::filesystem::path(std::u8string(value.begin(), value.end()));
        } else if (flags[i] == "--situation" && has_value) {
            const auto value = flags[++i];
            situation = std::filesystem::path(std::u8string(value.begin(), value.end()));
        } else if (flags[i] == "--mp-connect" && has_value) {
            mp_connect = std::string(flags[++i]);
        } else if (flags[i] == "--mp-save-snapshot" && has_value) {
            const auto value = flags[++i];
            mp_save = std::filesystem::path(std::u8string(value.begin(), value.end()));
        } else if (flags[i] == "--mp-nick" && has_value) {
            mp_nick = std::string(flags[++i]);
        } else if (flags[i] == "--mp-console") {
            mp_console = true;
        } else if (flags[i] == "--mp-snapshot" && has_value) {
            const auto value = flags[++i];
            mp_snapshot = std::filesystem::path(std::u8string(value.begin(), value.end()));
        } else if (flags[i] == "--save-situation" && has_value) {
            save_situation = std::string(flags[++i]);
        } else if (flags[i] == "--realistic-air") {
            realistic_air = true;
        } else if (flags[i] == "--spawn" && has_value) {
            const auto value = std::string(flags[++i]);
            start_view = value == "cab" ? 1 : value == "car" ? 2 : value == "above" ? 3 : 0;
        } else if (flags[i] == "--track-control") {
            track_control = true;
        } else if (flags[i] == "--no-sound") {
            options.sound = false;
        } else if (flags[i] == "--no-discord") {
            options.discord = false;
        } else if (flags[i] == "--editor") {
            // The map editor round the game (docs/editor.md); no headset there.
            options.editor = true;
        } else if (flags[i] == "--mcp-port" && has_value) {
            options.editor_mcp_port = static_cast<std::uint16_t>(std::clamp(std::atoi(std::string(flags[++i]).c_str()), 1024, 65535));
        } else if (flags[i] == "--mcp-token" && has_value) {
            options.editor_mcp_token = std::string(flags[++i]);
        } else if (flags[i] == "--project" && has_value) {
            // The editor's project opened at start (docs/editor.md, 2.3).
            const auto text = flags[++i];
            options.editor_project = std::filesystem::path(std::u8string(text.begin(), text.end()));
        } else if (flags[i] == "--editor-fps" && has_value) {
            options.editor_fps = openrts::viewer::clamp_fps_limit(std::atoi(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--sound-offline") {
            options.sound_offline = true;
        } else if (flags[i] == "--capture" && has_value) {
            options.capture_path = std::string(flags[++i]);
        } else if (flags[i] == "--capture-at" && has_value) {
            options.capture_at = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--cloud-cover" && has_value) {
            options.cloud_cover = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--capture-series" && has_value) {
            options.capture_series = static_cast<std::uint32_t>(std::max(std::atoi(std::string(flags[++i]).c_str()), 0));
        } else if (flags[i] == "--capture-switch" && i + 2 < flags.size()) {
            const auto id = static_cast<std::uint32_t>(std::atoi(std::string(flags[++i]).c_str()));
            const auto state = static_cast<std::uint32_t>(std::atoi(std::string(flags[++i]).c_str()));
            options.capture_switches.emplace_back(id, state);
        } else if (flags[i] == "--capture-switch-at" && i + 3 < flags.size()) {
            openrts::viewer::WindowOptions::TimedSwitch s;
            s.at = std::atof(std::string(flags[++i]).c_str());
            s.id = static_cast<std::uint32_t>(std::atoi(std::string(flags[++i]).c_str()));
            s.state = static_cast<std::uint32_t>(std::atoi(std::string(flags[++i]).c_str()));
            options.capture_timed_switches.push_back(s);
        } else if (flags[i] == "--capture-air") {
            options.capture_air = true;
        } else if (flags[i] == "--capture-menu" && has_value) {
            const int item = std::atoi(std::string(flags[++i]).c_str());
            if (options.capture_menu) {
                options.capture_menu_more.push_back(item);
            } else {
                options.capture_menu = item;
            }
        } else if (flags[i] == "--capture-inspect") {
            options.capture_inspect = true;
        } else if (flags[i] == "--capture-ok") {
            options.capture_ok = true;
        } else if (flags[i] == "--capture-report") {
            options.capture_report = true;
        } else if (flags[i] == "--capture-tape") {
            options.capture_tape = true;
        } else if (flags[i] == "--capture-profile") {
            options.capture_profile = true;
        } else if (flags[i] == "--capture-ui") {
            options.capture_ui = true;
        } else if (flags[i] == "--capture-boarding") {
            options.capture_boarding = true;
        } else if (flags[i] == "--capture-minimise") {
            options.capture_minimise = true;
        } else if (flags[i] == "--capture-uncouple" && has_value) {
            options.capture_uncouple = static_cast<std::size_t>(std::atoi(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--capture-couple" && has_value) {
            options.capture_couple = std::string(flags[++i]) != "rear";
        } else if (flags[i] == "--capture-screen-click" && has_value) {
            const std::string value(flags[++i]);
            const auto colon = value.find(':');
            if (colon != std::string::npos)
                options.capture_screen_click = std::pair{static_cast<std::uint32_t>(std::atoi(value.substr(0, colon).c_str())),
                                                         static_cast<std::size_t>(std::atoi(value.substr(colon + 1).c_str()))};
        } else if (flags[i] == "--capture-hand-switch") {
            options.capture_hand_switch = true;
        } else if (flags[i] == "--capture-board" && has_value) {
            options.capture_board.push_back(static_cast<std::size_t>(std::atoi(std::string(flags[++i]).c_str())));
        } else if (flags[i] == "--capture-passage" && has_value) {
            options.capture_passage = static_cast<std::size_t>(std::atoi(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--vr") {
            options.vr = true;
        } else if (flags[i] == "--vr-fake") {
            options.vr = options.vr_fake = true;
            unsigned w = 0, h = 0;
            if (has_value && std::sscanf(std::string(flags[i + 1]).c_str(), "%ux%u", &w, &h) == 2) {
                options.vr_fake_width = w;
                options.vr_fake_height = h;
                ++i;
            }
        } else if (flags[i] == "--vr-scale" && has_value) {
            options.vr_scale = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--fps-background") {
            options.fps_background = true;
        } else if (flags[i] == "--shadow-cache-check") {
            options.shadow_cache_check = true;
        } else if (flags[i] == "--fly-test" && has_value) {
            options.fly_speed = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
            if (i + 1 < flags.size() && !flags[i + 1].empty() && flags[i + 1][0] != '-')
                options.fly_turn = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--fps-limit" && has_value) {
            options.fps_limit = openrts::viewer::clamp_fps_limit(std::atoi(std::string(flags[++i]).c_str()));
            fps_given = true;
        } else if (flags[i] == "--capture-drive" && has_value) {
            options.capture_drive = static_cast<std::size_t>(std::atoi(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--developer") {
            // "For developers" on for this run only (viewer_state.hpp).
            openrts::viewer::set_developer_mode(true, false);
        } else if (flags[i] == "--capture-panel" && has_value) {
            // The panels on a tab with their sections open: general,
            // graphics, train, world, performance, controls.
            const std::string tab(flags[++i]);
            const char* tabs[] = {"general", "graphics", "train", "world", "performance", "controls"};
            for (int k = 0; k < 6; ++k)
                if (tab == tabs[k]) openrts::viewer::set_capture_panel(k);
            options.capture_ui = true;
        } else if (flags[i] == "--capture-cab") {
            options.capture_cab = true;
        } else if (flags[i] == "--capture-car" && has_value) {
            options.capture_car = static_cast<std::size_t>(std::atoi(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--capture-turn" && has_value) {
            options.capture_turn = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--capture-camera" && i + 6 < flags.size()) {
            std::array<float, 6> c{};
            for (auto& v : c) v = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
            options.capture_camera = c;
        } else if (flags[i] == "--hdr") {
            options.hdr = true;
        } else if (flags[i] == "--hdr-output") {
            options.hdr_output = true;
        } else if (flags[i] == "--hdr-paper-white" && has_value) {
            options.hdr_paper_white = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--hdr-peak" && has_value) {
            options.hdr_peak = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--hdr-encoding" && has_value) {
            const auto value = flags[++i];
            if (value != "linear" && value != "gamma") {
                std::cerr << trf("Unknown HDR encoding: %s (linear or gamma)", std::string(value).c_str()) << '\n';
                return exit_code::content_failed;
            }
            options.hdr_linear = value == "linear";
        } else if (flags[i] == "--pbr" && has_value) {
            const auto value = flags[++i];
            if (value != "on" && value != "off") {
                std::cerr << trf("Unknown --pbr value: %s (on or off)", std::string(value).c_str()) << '\n';
                return exit_code::content_failed;
            }
            options.pbr = value == "on";
        } else if (flags[i] == "--frame-log" && has_value) {
            options.frame_log = std::string(flags[++i]);
        } else if (flags[i] == "--shader-dir" && has_value) {
            // The renderer's WGSL read from this folder (renderer/shaders of a
            // source tree) instead of the built-in copy (docs/shaders.md).
            const auto folder = std::string(flags[++i]);
            openrts::renderer::set_shader_directory(fs::path(std::u8string(folder.begin(), folder.end())));
        } else if (flags[i] == "--native-sky" && has_value) {
            const auto value = flags[++i];
            if (value != "on" && value != "off") {
                std::cerr << trf("Unknown --native-sky value: %s (on or off)", std::string(value).c_str()) << std::endl;
                return exit_code::content_failed;
            }
            options.native_sky = value == "on";
        } else if (flags[i] == "--sky-light" && has_value) {
            const auto value = flags[++i];
            if (value != "on" && value != "off") {
                std::cerr << trf("Unknown --sky-light value: %s (on or off)", std::string(value).c_str()) << std::endl;
                return exit_code::content_failed;
            }
            options.sky_light = value == "on";
        } else if (flags[i] == "--capture-switch-path") {
            options.capture_switch_path = true;
        } else if (flags[i] == "--reshade-depth" && has_value) {
            options.reshade_depth = std::string(flags[++i]) != "off";
        } else if (flags[i] == "--backend" && has_value) {
            const auto value = std::string(flags[++i]);
            options.backend = openrts::renderer::parse_graphics_backend(value);
            if (!options.backend) std::cerr << trf("Unknown --backend %s (auto, vulkan, dx12, opengl).", value.c_str()) << std::endl;
        } else if (flags[i] == "--volume" && has_value) {
            options.sound_volume = std::clamp(std::stof(std::string(flags[++i])), 0.0f, 1.0f);
        } else if (flags[i] == "--msaa" && has_value) {
            const int samples = std::stoi(std::string(flags[++i]));
            options.msaa = samples >= 8 ? 8u : samples >= 4 ? 4u : samples >= 2 ? 2u : 1u;
        } else if (flags[i] == "--no-batching") {
            options.batching = false;
        } else if (flags[i] == "--no-vsync") {
            options.vsync = false;
        } else if (flags[i] == "--shadow-cache" && has_value) {
            options.shadow_cache = std::string(flags[++i]) != "off";
        } else if (flags[i] == "--parallax" && has_value) {
            options.parallax = std::string(flags[++i]) != "off";
        } else if (flags[i] == "--compress-textures" && has_value) {
            const std::string value(flags[++i]);
            options.compress_textures = value == "off" ? 0 : value == "memory" ? 1 : 2;
        } else if (flags[i] == "--save-view-after" && has_value) {
            options.save_view_after = std::atof(std::string(flags[++i]).c_str());
        } else if (flags[i] == "--save-game-after" && i + 2 < flags.size()) {
            const double after = std::atof(std::string(flags[++i]).c_str());
            options.save_game_after = std::pair{after, std::string(flags[++i])};
        } else if (flags[i] == "--texture-size" && has_value) {
            const std::string value(flags[++i]);
            options.texture_size = value == "1024" ? 1 : value == "512" ? 2 : value == "256" ? 3 : 0;
        } else if (flags[i] == "--cab-shadows" && has_value) {
            options.cab_shadows = std::string(flags[++i]) != "off";
        } else if (flags[i] == "--window-mode" && has_value) {
            const auto value = std::string(flags[++i]);
            options.window_mode = openrts::viewer::parse_window_mode(value);
            if (!options.window_mode)
                std::cerr << trf("Unknown --window-mode %s (windowed, borderless, fullscreen).", value.c_str()) << std::endl;
        } else if (flags[i] == "--parallel-recording" && has_value) {
            options.parallel_recording = std::string(flags[++i]) != "off";
        } else if (flags[i] == "--paused") {
            options.start_paused = true;
        } else if (flags[i] == "--multi-draw" && has_value) {
            options.multi_draw = std::string(flags[++i]) != "off";
        } else if (flags[i] == "--shadow-settings" && has_value) {
            options.shadow_settings = std::string(flags[++i]);
        } else if (flags[i] == "--headlight-reach" && has_value) {
            options.headlight_reach = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--lamp-shadows" && has_value) {
            options.lamp_shadows = std::atoi(std::string(flags[++i]).c_str());
        } else if (flags[i] == "--ground-bounce" && has_value) {
            options.ground_bounce = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--material-view" && has_value) {
            const std::string view(flags[++i]);
            const char* names[] = {"none",     "base",       "roughness",  "metallic",     "normal",      "ao",        "emissive",
                                   "rays-sun", "rays-lamps", "rays-pick",  "lighting",     "hit-albedo",  "hit-emission", "hit-normal",
                                   "reflections"};
            for (int k = 0; k < 15; ++k) {
                if (view == names[k]) options.material_view = k;
            }
        } else if (flags[i] == "--auto-exposure" && has_value) {
            options.auto_exposure = std::string(flags[++i]) == "on";
        } else if (flags[i] == "--auto-exposure-strength" && has_value) {
            options.auto_exposure_strength = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--sky-light-strength" && has_value) {
            options.sky_light_strength = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--sky-reflections" && has_value) {
            options.sky_reflections = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--sky-reflections-indoors" && has_value) {
            options.sky_reflections_indoors = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--sky-light-tunnel" && has_value) {
            options.sky_light_tunnel = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--lamps-daylight" && has_value) {
            options.lamps_daylight = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--light-range" && has_value) {
            options.light_range = static_cast<float>(std::atof(std::string(flags[++i]).c_str()));
        } else if (flags[i] == "--effects" && has_value) {
            options.effects = std::string(flags[++i]);
        } else if (flags[i] == "--experimental") {
            options.shading = openrts::renderer::ShadingPath::experimental;
        } else if (flags[i] == "--time" && has_value) {
            options.time_of_day = openrts::formats::parse_time_of_day(std::string(flags[++i]));
            time_given = true;
        } else if (flags[i] == "--speed" && has_value) {
            options.time_speed = std::stof(std::string(flags[++i]));
        } else if (flags[i] == "--season" && has_value) {
            const auto value = flags[++i];
            constexpr std::string_view seasons[] = {"spring", "summer", "autumn", "winter"};
            const auto it = std::find(std::begin(seasons), std::end(seasons), value);
            if (it == std::end(seasons)) {
                std::cerr << trf("Unknown season: %s", std::string(value).c_str()) << '\n';
                return exit_code::content_failed;
            }
            options.season = static_cast<openrts::renderer::rts::Season>(it - std::begin(seasons));
            season_given = true;
        } else if (flags[i] == "--snow-eddies") {
            options.snow_eddies = true;
        } else if (flags[i] == "--snow-volume") {
            options.snow_volume = true;
        } else if (flags[i] == "--wind" && has_value) {
            options.wind = std::clamp(static_cast<float>(std::atof(std::string(flags[++i]).c_str())), 0.0f, 40.0f);
        } else if (flags[i] == "--weather" && has_value) {
            const auto value = flags[++i];
            // storm: openRTS's thunderstorm, rain with lightning.
            constexpr std::string_view weathers[] = {"clear", "snow", "rain", "storm"};
            const auto it = std::find(std::begin(weathers), std::end(weathers), value);
            if (it == std::end(weathers)) {
                std::cerr << trf("Unknown weather: %s", std::string(value).c_str()) << '\n';
                return exit_code::content_failed;
            }
            const auto index = it - std::begin(weathers);
            options.storm = index == 3;
            options.weather = options.storm ? openrts::renderer::rts::Weather::rain : static_cast<openrts::renderer::rts::Weather>(index);
            weather_given = true;
        } else {
            std::cerr << trf("Unknown viewer option: %s", std::string(flags[i]).c_str()) << '\n';
            return exit_code::content_failed;
        }
    }

    // A server (--mp-connect) names the route, its season and weather at the
    // login: the route it plays is opened (a --route given is only checked).
    std::shared_ptr<openrts::net::RtsConnection> connection;
    std::string server_route;
    if (!mp_connect.empty()) {
        connection = std::make_shared<openrts::net::RtsConnection>();
        const auto reply = login_server(*connection, mp_connect, mp_nick, mp_console);
        if (!reply) return exit_code::network_failed;
        server_route = openrts::net::to_utf8(reply->route);
        if (!season_given && reply->season < 4) options.season = static_cast<openrts::renderer::rts::Season>(reply->season);
        if (!weather_given && reply->weather < 3) options.weather = static_cast<openrts::renderer::rts::Weather>(reply->weather);
        const auto given = fs::path(std::u8string(path.begin(), path.end())).filename().u8string();
        if (path.empty()) {
            mode = "--route";
        } else if (openrts::core::fold_case(std::string(given.begin(), given.end())) != openrts::core::fold_case(server_route)) {
            std::cout << trf("net: the server plays route %s, not %s: %s is opened", server_route.c_str(), std::string(path).c_str(),
                             server_route.c_str())
                      << std::endl;
        }
        path = server_route;
    }

    // A debug view with a train: its saved game, unless --load gives one.
    if (load_game.empty() && !view_save.empty()) load_game = view_save;

    // --load: a saved game (docs/saves.md). Its header names the route, the
    // scenario and the clock: the world starts so, the save goes over it.
    if (!load_game.empty()) {
        std::ifstream save(load_game, std::ios::binary);
        if (!save) {
            std::cerr << trf("Cannot read the saved game %s", openrts::core::path_text(load_game).c_str()) << '\n';
            return exit_code::content_failed;
        }
        std::map<std::string, std::string> header;
        for (std::string line; std::getline(save, line) && !line.starts_with("@@");) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto equals = line.find('=');
            if (equals != std::string::npos && !line.starts_with('#')) header[line.substr(0, equals)] = line.substr(equals + 1);
        }
        if (mode == "--route" && !path.empty() && openrts::core::fold_case(openrts::core::path_text(fs::path(std::u8string(path.begin(), path.end())).filename()))
                                                       != openrts::core::fold_case(header["route"])) {
            std::cerr << trf("The saved game is from route %s, not %s", header["route"].c_str(), std::string(path).c_str()) << '\n';
            return exit_code::content_failed;
        }
        if (activity_name.empty()) activity_name = header["activity_file"];
        if (!time_given && header.contains("time")) {
            options.time_of_day = static_cast<std::int32_t>(std::atof(header["time"].c_str()));
            time_given = true;
        }
        if (!season_given && header.contains("season")) {
            options.season = static_cast<openrts::renderer::rts::Season>(std::clamp(std::atoi(header["season"].c_str()), 0, 3));
            season_given = true;
        }
        if (!weather_given && header.contains("weather")) {
            options.weather = static_cast<openrts::renderer::rts::Weather>(std::clamp(std::atoi(header["weather"].c_str()), 0, 2));
            options.storm = header["storm"] == "1";
            weather_given = true;
        }
        std::cout << (activity_name.empty() ? trf("saved game: %s (route %s)", openrts::core::path_text(load_game).c_str(), header["route"].c_str())
                                            : trf("saved game: %s (route %s, scenario %s)", openrts::core::path_text(load_game).c_str(), header["route"].c_str(),
                                                  activity_name.c_str()))
                  << std::endl;
    }

    if (!fps_given) {
        if (const auto fps = openrts::viewer::remembered("fps_limit")) options.fps_limit = openrts::viewer::clamp_fps_limit(std::atoi(fps->c_str()));
    }
    if (!options.window_mode) {
        if (const auto remembered_mode = openrts::viewer::remembered("window_mode"))
            options.window_mode = openrts::viewer::parse_window_mode(*remembered_mode);
    }

    if (mode != "--shape" && mode != "--route") return exit_code::success;
    if (!root && options.view && !options.view->root.empty()) root = fs::path(std::u8string(options.view->root.begin(), options.view->root.end()));
    auto target = locate(path, root, mode == "--route" ? "ROUTES" : "GLOBAL/SHAPES");
    if (!target) {
        std::cerr << trf("Cannot locate %s (give an existing path, or --root with a route name).", std::string(path).c_str()) << '\n';
        return exit_code::content_failed;
    }

    // Content VFS: packs, folders, patches, mods (openrts.ini), plus --mount.
    auto vfs = std::make_shared<openrts::core::Vfs>();
    const auto config = target->installation ? openrts::core::load_installation_config(target->root)
                                             : openrts::core::InstallationConfig{};
    if (target->installation) {
        openrts::core::mount_installation(*vfs, target->root, config);
    } else {
        vfs->mount_directory(target->root, {.layer = openrts::core::VfsLayer::folder});
    }
    int mount_order = 1000;
    for (const auto& extra : mounts) {
        const openrts::core::VfsMountOptions mount{.layer = openrts::core::VfsLayer::mod, .priority = mount_order++};
        if (fs::is_directory(extra)) {
            vfs->mount_directory(extra, mount);
        } else {
            vfs->mount_zip(extra, mount);
        }
    }
    vfs->build_index();
    // A server names its route as rts_server.exe does: the .trk's RouteID in
    // lower case. The folder of that name in its own spelling; else the
    // folder whose RouteID it is (Suojarvi V2's is suojarvi).
    if (connection) {
        if (const auto folder = openrts::core::VirtualPath::parse("ROUTES")) {
            bool found = false;
            for (const auto& entry : vfs->list(*folder)) {
                if (entry.directory && entry.path.key() == target->path.key()) {
                    target->path = entry.path;
                    found = true;
                }
            }
            for (const auto& entry : vfs->list(*folder)) {
                if (found) break;
                if (!entry.directory) continue;
                try {
                    const auto definition = openrts::formats::load_route_definition(*vfs, entry.path);
                    if (!definition.route_id.empty() && openrts::core::fold_case(definition.route_id) == openrts::core::fold_case(server_route)) {
                        std::cout << trf("net: route %s is the RouteID of %s", server_route.c_str(), entry.path.str().c_str()) << std::endl;
                        target->path = entry.path;
                        found = true;
                    }
                } catch (const std::exception&) {
                    // Not a route (no .trk, or one that does not read): not this one.
                }
            }
        }
    }
    // The shared content the route's .trk mounts (ORTSAddMountRoutePath: a
    // converted ZDS route's ZDS_General) shows under its own folders.
    if (mode == "--route") {
        for (const auto& mount : openrts::formats::mount_route_paths(*vfs, target->path))
            std::cout << (mount.error.empty()
                              ? trf("content: ROUTES/%s mounted onto %s", mount.name.c_str(), target->path.str().c_str())
                              : trf("content: ROUTES/%s mounted onto %s failed: %s", mount.name.c_str(), target->path.str().c_str(),
                                    mount.error.c_str()))
                      << '\n';
    }
    const auto stats = vfs->stats();
    std::cout << trf("content: %s -> %s (%zu sources, %zu files)", openrts::core::path_text(target->root).c_str(), target->path.str().c_str(), stats.sources,
                     stats.files)
              << '\n';
    // MVer = 1 in RTS's registry key (core/installation.hpp), where the
    // rights let it be set.
    if (openrts::core::registry_mver() == false) {
        if (openrts::core::set_registry_mver()) {
            std::cout << tr("RTS's registry: MVer set to 1 (without it traction motors trip on some trains)") << '\n';
        } else {
            std::cout << tr("RTS's registry: MVer is not 1 and cannot be set without an administrator's rights: traction motors may trip on some trains. The launcher's Settings set it (Windows asks for the rights).")
                      << '\n';
        }
    }
    for (const auto& source : vfs->sources()) {
        // The layer's name as the log's language has it.
        const char* layer = openrts::core::to_string(source.layer);
        switch (source.layer) {
        case openrts::core::VfsLayer::base_pack: layer = tr("base"); break;
        case openrts::core::VfsLayer::folder: layer = tr("folder"); break;
        case openrts::core::VfsLayer::patch_pack: layer = tr("patch"); break;
        case openrts::core::VfsLayer::mod: layer = tr("mod"); break;
        }
        std::cout << (source.error.empty() ? trf("  %s: %s (%zu files)", layer, source.name.c_str(), source.files)
                                           : trf("  %s: %s (%zu files) error: %s", layer, source.name.c_str(), source.files, source.error.c_str()))
                  << '\n';
    }

    const bool watching = hot_reload && config.hot_reload.value_or(true);
    if (watching) {
        vfs->start_watching({.reconcile_interval = std::chrono::seconds(config.reconcile_seconds)});
    }

    // An RTS startup snapshot (docs/net.md): from a file (--mp-snapshot) or
    // from a live server (--mp-connect, then the scene watches its game). Its
    // time of day here, the rest when the route scene is up.
    std::shared_ptr<const openrts::net::Snapshot> snapshot;
    std::vector<openrts::net::ReceivedPackage> early;
    std::optional<openrts::net::Bytes> snapshot_bytes;
    std::string snapshot_source;
    if (connection) {
        if (!vfs->is_directory(target->path)) {
            std::cerr << trf("The server plays route %s: it is not in %s", server_route.c_str(), openrts::core::path_text(target->root).c_str()) << std::endl;
            report_status("no-route " + server_route);
            return exit_code::content_failed;
        }
        snapshot_bytes = wait_for_world(*connection, mp_connect, mp_nick, server_route, early, mp_console);
        if (!snapshot_bytes) return exit_code::network_failed;
        snapshot_source = mp_connect;
        // The world as the server sent it, kept for opening it again without
        // the network (--mp-snapshot): the last one in the settings folder
        // always, and where --mp-save-snapshot says.
        const auto last = openrts::viewer::user_data_directory() / "last_server_snapshot.bin";
        for (const auto& file : {last, mp_save}) {
            if (file.empty()) continue;
            std::ofstream(file, std::ios::binary)
                .write(reinterpret_cast<const char*>(snapshot_bytes->data()), static_cast<std::streamsize>(snapshot_bytes->size()));
            std::cout << trf("net: snapshot saved to %s", openrts::core::path_text(file).c_str()) << std::endl;
        }
    } else if (!mp_snapshot.empty()) {
        std::ifstream in(mp_snapshot, std::ios::binary);
        if (!in) {
            std::cerr << trf("Cannot read %s", openrts::core::path_text(mp_snapshot).c_str()) << '\n';
            return exit_code::content_failed;
        }
        snapshot_bytes = openrts::net::Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        snapshot_source = openrts::core::path_text(mp_snapshot);
    }
    if (snapshot_bytes) {
        auto read = openrts::net::read_snapshot(*snapshot_bytes);
        for (const auto& problem : read.problems) std::cout << trf("snapshot: %s", problem.c_str()) << '\n';
        std::cout << trf("snapshot: %s: %zu junctions, %zu signal heads, %zu trains", snapshot_source.c_str(), read.snapshot.junctions.size(),
                         read.snapshot.signals.size(), read.snapshot.trains.size())
                  << std::endl;
        if (read.snapshot.time && !time_given) {
            options.time_of_day = static_cast<std::int32_t>(*read.snapshot.time);
            std::cout << trf("snapshot: time of day %d:%d%d", static_cast<int>(options.time_of_day / 3600),
                             static_cast<int>(options.time_of_day / 60 % 60 / 10), static_cast<int>(options.time_of_day / 60 % 10))
                      << std::endl;
        }
        snapshot = std::make_shared<const openrts::net::Snapshot>(std::move(read.snapshot));
    }

    // An RTS scenario (docs/activities.md): its time, season and weather
    // unless given; its trains and the player's start in the scene.
    std::shared_ptr<const openrts::formats::Activity> activity;
    openrts::core::VirtualPath activity_folder;
    if (!activity_name.empty()) {
        if (mode != "--route") {
            std::cerr << tr("--activity needs a route") << '\n';
            return exit_code::content_failed;
        }
        auto file = openrts::formats::load_activity(*vfs, target->path, activity_name);
        if (!file) {
            std::cerr << trf("No scenario %s in %s/RTS_ACT", activity_name.c_str(), target->path.str().c_str()) << '\n';
            return exit_code::content_failed;
        }
        if (!file->activity.ok()) {
            std::cerr << file->path.str() << ": " << file->activity.error << '\n';
            return exit_code::content_failed;
        }
        const auto& a = file->activity;
        std::cout << trf("activity: %s: \"%s\", %zu services, %zu events, starts %d:%d%d", file->path.str().c_str(), a.name.c_str(),
                         a.services.size(), a.event_count(), static_cast<int>(a.start_time / 3600), static_cast<int>(a.start_time / 60 % 60 / 10),
                         static_cast<int>(a.start_time / 60 % 10))
                  << std::endl;
        if (!time_given) options.time_of_day = a.start_time;
        if (!season_given) options.season = static_cast<openrts::renderer::rts::Season>(a.season);
        if (!weather_given) options.weather = static_cast<openrts::renderer::rts::Weather>(a.weather);
        activity_folder = openrts::formats::activity_folder(target->path, file->file).value_or(openrts::core::VirtualPath{});
        activity = std::make_shared<const openrts::formats::Activity>(std::move(file->activity));
    }

    const openrts::viewer::SceneContent content{
        .vfs = vfs, .watching = watching, .consist = consist, .path = train_path, .track_control = track_control,
        .start_state = start_state, .start_chocks = start_chocks, .situation = situation, .start_view = start_view, .realistic_air = realistic_air,
        .save_situation = save_situation, .root = target->root, .snapshot = snapshot, .connection = connection,
        .early = std::move(early), .console = mp_console, .activity = activity, .activity_folder = activity_folder,
        .load_game = load_game, .activity_name = activity_name};
    auto loaded = mode == "--shape" ? openrts::viewer::load_shape_scene(content, target->path)
                                    : openrts::viewer::load_route_scene(content, target->path);

    const auto root_text = target->root.u8string();
    options.identity = {
        .root = std::string(root_text.begin(), root_text.end()),
        .mode = std::string(mode.substr(2)),
        .content = target->path.str(),
    };
    if (!loaded.scene) {
        std::cerr << loaded.error << '\n';
        return exit_code::content_failed;
    }
    if (connection) report_status("playing");
    return openrts::viewer::run_window_viewer(*loaded.scene, options);
}

#ifdef _WIN32
// One argument for CreateProcess's command line (the C runtime's rules:
// quotes around it, a quote and the backslashes before it escaped).
std::wstring command_argument(const std::wstring& text) {
    if (!text.empty() && text.find_first_of(L" \t\"") == std::wstring::npos) return text;
    std::wstring out = L"\"";
    for (std::size_t i = 0;; ++i) {
        std::size_t slashes = 0;
        while (i < text.size() && text[i] == L'\\') {
            ++slashes;
            ++i;
        }
        if (i == text.size()) {
            out.append(slashes * 2, L'\\');
            break;
        }
        if (text[i] == L'"') {
            out.append(slashes * 2 + 1, L'\\');
        } else {
            out.append(slashes, L'\\');
        }
        out += text[i];
    }
    out += L'"';
    return out;
}

std::wstring wide_text(const std::string_view text) {
    if (text.empty()) return {};
    const int units = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>((std::max)(units, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), units);
    return out;
}
#endif

// The map editor once more, on its project's built route (the Edit panel's
// "Open the project's route"): the same flags, the route and the project
// replaced, the log going on where this one's went.
void start_editor_again(const openrts::viewer::EditorRestart& again, const std::vector<std::string_view>& flags) {
#ifdef _WIN32
    std::vector<std::string> args{"--editor", "--route", again.route};
    for (std::size_t i = 0; i < flags.size(); ++i) {
        if ((flags[i] == "--project" || flags[i] == "--route") && i + 1 < flags.size()) {
            ++i;
            continue;
        }
        if (flags[i] == "--editor") continue; // given first
        args.emplace_back(flags[i]);
    }
    args.insert(args.end(), {"--project", again.project});
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    std::wstring line = command_argument(exe);
    for (const auto& a : args) line += L" " + command_argument(wide_text(a));
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION info{};
    // Without a console of its own (started by the menu): none for the new one either.
    const DWORD creation = GetConsoleWindow() ? 0 : CREATE_NO_WINDOW;
    if (CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, creation, nullptr, nullptr, &startup, &info)) {
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    } else {
        std::cerr << trf("The editor could not start again (error %lu).", static_cast<unsigned long>(GetLastError())) << '\n';
    }
#else
    static_cast<void>(again);
    static_cast<void>(flags);
#endif
}
#endif

} // namespace

int main(const int argc, char* argv[]) {
#ifdef _WIN32
    // The console takes the program's UTF-8 as such (chcp 65001): its
    // Russian lines came out in the console's code page, 866 (testers,
    // 2026-12-04). The game's menu sets it as well; a viewer started alone
    // needs its own.
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    // The console's lines (F2) from the first one on.
    openrts::viewer::start_log_capture();
    openrts::viewer::install_crash_report();
    print_banner();
    // Imported models are kept between runs (assets/model_loader.hpp); the
    // key holds the file's size and time and the importer's version.
    openrts::assets::set_model_cache_directory(openrts::viewer::user_data_directory() / "cache" / "assets");

#ifdef OPENRTS_HAS_WGPU
#ifdef _WIN32
    // Every argument as UTF-8, as the rest of the program takes text. The C
    // runtime's argv is in the system code page: a Cyrillic path name, consist,
    // nick or folder did not match the content (only --consist and --mp-nick
    // were converted before 2026-11-06; the menu's paths of Kuban_RTS were
    // not found).
    std::vector<std::string> utf8_args;
    {
        int count = 0;
        if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
            for (int i = 1; i < count; ++i) {
                const int length = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
                std::string text(static_cast<std::size_t>((std::max)(length, 1)), '\0');
                WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.data(), length, nullptr, nullptr);
                text.resize(text.empty() ? 0 : text.size() - 1);
                utf8_args.push_back(std::move(text));
            }
            LocalFree(wide);
        }
    }
    static_cast<void>(argc);
    static_cast<void>(argv);
    const std::vector<std::string_view> args(utf8_args.begin(), utf8_args.end());
#else
    const std::vector<std::string_view> args(argv + 1, argv + argc);
#endif
    if (args.size() == 2 && args[0] == "--ace") return run_ace_upload_check(args[1]);
    // `--window --view <file|name|last>` reopens a saved debug view.
    if (args.size() >= 3 && args[0] == "--window" && args[1] == "--view") {
        return run_window("--view", {}, {args.begin() + 1, args.end()});
    }
    // `--window ... --mp-connect <address> ...` without --route: the route is
    // the server's (the flags in any order).
    if (args.size() >= 3 && args[0] == "--window" && args[1] != "--route" && args[1] != "--shape" &&
        std::find(args.begin(), args.end(), "--mp-connect") != args.end()) {
        return run_window("--route", {}, {args.begin() + 1, args.end()});
    }
    if (args.size() >= 3 && args[0] == "--window") {
        // The game's menu starts the map editor this way (--window --route
        // <name> ... --editor): its "Open the project's route" starts it
        // again from here too. Before (testers 2026-12-09, v0.66.0) only
        // `--editor ...` did, and from the menu the editor just closed.
        const std::vector<std::string_view> flags(args.begin() + 3, args.end());
        const int code = run_window(args[1], args[2], flags);
        if (const auto again = openrts::viewer::take_editor_restart()) start_editor_again(*again, flags);
        return code;
    }
    // `--editor [--route <name>] [flags]`: the map editor (docs/editor.md)
    // on a route, by default the one it had last, else the start menu's.
    if (!args.empty() && args[0] == "--editor") {
        std::vector<std::string_view> rest(args.begin() + 1, args.end());
        std::string route;
        if (rest.size() >= 2 && rest[0] == "--route") {
            route = std::string(rest[1]);
            rest.erase(rest.begin(), rest.begin() + 2);
        } else if (const auto last = openrts::viewer::remembered("editor_route")) {
            route = *last;
        } else if (const auto chosen = openrts::viewer::remembered("launcher_route")) {
            route = *chosen;
        }
        if (route.empty()) {
            std::cerr << tr("The map editor: which route? openrts_viewer --editor --route <name>") << '\n';
            return exit_code::content_failed;
        }
        openrts::viewer::remember("editor_route", route);
        const std::vector<std::string_view> flags = rest;
        rest.emplace_back("--editor");
        // The strings live on in `route` and `args` till the window closes.
        const int code = run_window("--route", route, rest);
        if (const auto again = openrts::viewer::take_editor_restart()) start_editor_again(*again, flags);
        return code;
    }
#else
    static_cast<void>(argc);
    static_cast<void>(argv);
#endif
    return 0;
}

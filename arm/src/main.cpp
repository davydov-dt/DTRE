// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-arm: the dispatchers' workstation (АРМ ДСП/ДНЦ), a program of its
// own on OpenGL (docs/native-signalling-implementation.md, "Modules"): it
// never loads WebGPU, so it runs on an office PC.
//
// With no arguments it is the simulator (dispatch/workplace.hpp): the consoles work with
// the interlocking library and the simulator's trains in the same process,
// no game and no server.
//   openrts-arm                         the simulator, the ДСП of the line's first station of a person
//   openrts-arm --seat dnc              the ДНЦ's seat; --seat Липовая: that station's ДСП
//   openrts-arm --play file.json5       a recording played from its start, or a snapshot to go on from
//   openrts-arm --play file.json5 --until-tick 4000 --capture out.png [--show graph,selector]
//       [--select signal:Н] [--open faults,trains] [--script "desk.click:signal:Н;step:20"] [--live 5]
//                                       a still picture of a recording's moment (--live: after its time
//                                       has run for real that many seconds)
//   openrts-arm --line file.json5 --records folder
//   openrts-arm --connect host:800 --nick Иванов [--password text] [--seat Берёзово|dnc|dnc:section,section]
//                                       a server's line in the simulator's place (the server: --signalling-line);
//                                       the same is «Файл» › «Подключиться к серверу…» (not in the menu
//                                       while a file trainer-only.txt lies beside the program)
// The simulator's windows stay where they were left: their layout is kept in
// the user's folder (arm/layout-1-dsp.ini, …-dnc.ini; «Вид» › «Расставить окна
// заново» gives the usual one). A capture keeps none unless --layouts names a folder.
// And the plan's screens drawn by the same windows from scenes:
//   openrts-arm --demo 01               the АРМ ДСП's main screen, live
//   openrts-arm --demo 17               the switch's legend
//   openrts-arm --demo 01 --capture out.png [--size 1920x1080] [--no-caption]
//   openrts-arm --demo 01 --scenes arm/demo      the scenes straight from the sources (no build to see a change)
// The scenes and the simulator's line are JSON5 files in arm-demo beside the program.

#include "demo.hpp"
#include "route_source.hpp"
#include "server_link.hpp"
#include "sound.hpp"

#include <openrts/dispatch/workplace.hpp>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/platform/event_pump.hpp>
#include <openrts/platform/power_throttling.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <GLFW/glfw3.h>
#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <charconv>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifndef APIENTRY
#define APIENTRY
#endif

namespace {

using namespace openrts;

struct Options {
    bool demo = false; // a scene of the plan's screens; else the simulator
    dispatch::WorkplaceOptions sim;
    std::string sheet = "01";
    std::string capture; // a PNG to write, then quit
    int width = 1920;
    int height = 1080;
    bool caption = true;
    bool list = false;
    double live = 0.0; // with --capture of the simulator: seconds its time runs for real before the picture
    double linger = 0.0; // with --capture and --connect: seconds the console stays on the server after the picture
    bool sound = true;   // --no-sound: the bells are not played (an automatic run); a capture is never heard either
    std::string scenes; // the scenes' folder when not arm-demo beside the program
};

void usage() {
    std::fputs("openrts-arm [--seat dnc|station] [--play file] [--until-tick N] [--line file] [--records folder] [--layouts folder] [--no-sound]\n"
               "            [--route name-or-folder [--root game-folder]]\n"
               "            [--connect host[:port] --nick name [--password text]]\n"
               "            [--capture out.png] [--size WxH] [--show ids] [--select kind:name] [--open parts] [--script steps]\n"
               "openrts-arm --demo NN [--capture out.png] [--size WxH] [--no-caption] [--scenes folder] | --list\n",
               stderr);
}

bool parse(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        const auto path = [](const char* text) { return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text))); };
        if (a == "--demo" && more) {
            o.sheet = argv[++i];
            o.demo = true;
        } else if (a == "--sim") o.demo = false;
        else if (a == "--line" && more) o.sim.line = path(argv[++i]);
        else if (a == "--root" && more) o.sim.route_root = path(argv[++i]);
        else if (a == "--route" && more) o.sim.route = argv[++i];
        else if (a == "--records" && more) o.sim.records = path(argv[++i]);
        else if (a == "--layouts" && more) o.sim.layouts = path(argv[++i]);
        else if (a == "--play" && more) o.sim.play = argv[++i];
        else if (a == "--until-tick" && more) o.sim.until = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--seat" && more) o.sim.seat = argv[++i];
        else if (a == "--connect" && more) o.sim.connect = argv[++i];
        else if (a == "--nick" && more) o.sim.nick = argv[++i];
        else if (a == "--password" && more) o.sim.password = argv[++i];
        else if (a == "--show" && more) o.sim.show = argv[++i];
        else if (a == "--select" && more) o.sim.select = argv[++i];
        else if (a == "--open" && more) o.sim.open = argv[++i];
        else if (a == "--script" && more) o.sim.script = argv[++i];
        else if (a == "--live" && more) o.live = std::strtod(argv[++i], nullptr);
        else if (a == "--linger" && more) o.linger = std::strtod(argv[++i], nullptr);
        else if (a == "--capture" && more) o.capture = argv[++i];
        else if (a == "--size" && more) {
            const std::string size = argv[++i];
            const auto x = size.find('x');
            if (x == std::string::npos) return false;
            const auto w = std::from_chars(size.data(), size.data() + x, o.width);
            const auto h = std::from_chars(size.data() + x + 1, size.data() + size.size(), o.height);
            if (w.ec != std::errc{} || h.ec != std::errc{} || o.width < 320 || o.height < 240) return false;
        } else if (a == "--scenes" && more) o.scenes = argv[++i];
        else if (a == "--no-caption") o.caption = false;
        else if (a == "--no-sound") o.sound = false;
        else if (a == "--list") o.list = o.demo = true;
        else return false;
    }
    if (o.sheet.size() == 1) o.sheet = "0" + o.sheet;
    return true;
}

// The few framebuffer calls a capture needs, past OpenGL 1.1's.
using GenFramebuffers = void(APIENTRY*)(GLsizei, GLuint*);
using BindFramebuffer = void(APIENTRY*)(GLenum, GLuint);
using FramebufferTexture2D = void(APIENTRY*)(GLenum, GLenum, GLenum, GLuint, GLint);
using CheckFramebufferStatus = GLenum(APIENTRY*)(GLenum);
using DeleteFramebuffers = void(APIENTRY*)(GLsizei, const GLuint*);
constexpr GLenum framebuffer_target = 0x8D40;   // GL_FRAMEBUFFER
constexpr GLenum colour_attachment0 = 0x8CE0;   // GL_COLOR_ATTACHMENT0
constexpr GLenum framebuffer_complete = 0x8CD5; // GL_FRAMEBUFFER_COMPLETE

class Capture {
public:
    bool open(const int width, const int height) {
        gen_ = reinterpret_cast<GenFramebuffers>(glfwGetProcAddress("glGenFramebuffers"));
        bind_ = reinterpret_cast<BindFramebuffer>(glfwGetProcAddress("glBindFramebuffer"));
        texture2d_ = reinterpret_cast<FramebufferTexture2D>(glfwGetProcAddress("glFramebufferTexture2D"));
        check_ = reinterpret_cast<CheckFramebufferStatus>(glfwGetProcAddress("glCheckFramebufferStatus"));
        delete_ = reinterpret_cast<DeleteFramebuffers>(glfwGetProcAddress("glDeleteFramebuffers"));
        if (!gen_ || !bind_ || !texture2d_ || !check_ || !delete_) return false;
        width_ = width;
        height_ = height;
        glGenTextures(1, &texture_);
        glBindTexture(GL_TEXTURE_2D, texture_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        gen_(1, &framebuffer_);
        bind_(framebuffer_target, framebuffer_);
        texture2d_(framebuffer_target, colour_attachment0, GL_TEXTURE_2D, texture_, 0);
        return check_(framebuffer_target) == framebuffer_complete;
    }
    void bind() const { bind_(framebuffer_target, framebuffer_); }
    std::vector<std::uint8_t> read() const {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width_) * height_ * 4);
        bind();
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        // OpenGL's rows go up from the bottom.
        const std::size_t row = static_cast<std::size_t>(width_) * 4;
        std::vector<std::uint8_t> line(row);
        for (int y = 0; y < height_ / 2; ++y) {
            auto* a = rgba.data() + static_cast<std::size_t>(y) * row;
            auto* b = rgba.data() + static_cast<std::size_t>(height_ - 1 - y) * row;
            std::memcpy(line.data(), a, row);
            std::memcpy(a, b, row);
            std::memcpy(b, line.data(), row);
        }
        for (std::size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
        return rgba;
    }
    ~Capture() {
        if (framebuffer_ && delete_) delete_(1, &framebuffer_);
        if (texture_) glDeleteTextures(1, &texture_);
    }

private:
    GenFramebuffers gen_ = nullptr;
    BindFramebuffer bind_ = nullptr;
    FramebufferTexture2D texture2d_ = nullptr;
    CheckFramebufferStatus check_ = nullptr;
    DeleteFramebuffers delete_ = nullptr;
    GLuint framebuffer_ = 0;
    GLuint texture_ = 0;
    int width_ = 0;
    int height_ = 0;
};

GLFWwindow* open_window(const Options& o, const std::string& title, const char** glsl) {
    // OpenGL 3.3 core, or 3.0 where the driver has no more.
    const int versions[][2] = {{3, 3}, {3, 0}};
    for (const auto& v : versions) {
        glfwDefaultWindowHints();
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, v[0]);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, v[1]);
        if (v[1] == 3) glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        if (!o.capture.empty()) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        else glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
        if (GLFWwindow* window = glfwCreateWindow(o.width, o.height, title.c_str(), nullptr, nullptr)) {
            *glsl = v[1] == 3 ? "#version 330" : "#version 130";
            return window;
        }
    }
    return nullptr;
}

int run(const Options& o) {
    const auto folder = o.scenes.empty() ? arm::demo_folder() : std::filesystem::path(reinterpret_cast<const char8_t*>(o.scenes.c_str()));
    if (o.list) {
        for (const auto& s : arm::demo_sheets(folder)) std::printf("%s\n", s.c_str());
        return 0;
    }
    ui::set_ui_language(ui::UiLanguage::russian);
    // Never slowed by Windows behind another window (power_throttling.hpp).
    if (const auto line = platform::never_throttle_line(); !line.empty()) std::printf("%s\n", line.c_str());
    arm::SceneResult loaded;
    if (o.demo) {
        loaded = arm::load_scene(folder, o.sheet);
        if (!loaded.scene) {
            std::fprintf(stderr, "openrts-arm: %s\n", loaded.error.c_str());
            return 2;
        }
    }
    if (!glfwInit()) {
        std::fputs("openrts-arm: no GLFW\n", stderr);
        return 3;
    }
    const std::string title = !o.demo || loaded.scene->console.title.empty() ? std::string("openRTS · АРМ") : loaded.scene->console.title;
    const char* glsl = nullptr;
    GLFWwindow* window = open_window(o, title, &glsl);
    if (!window) {
        std::fputs("openrts-arm: no OpenGL 3 window\n", stderr);
        glfwTerminate();
        return 3;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr; // a scene's layout is its own every run; the simulator keeps its own files (Workplace::between_frames)
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    const auto fonts = dispatch::load_fonts();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl);

    int status = 0;
    {
        std::unique_ptr<arm::DemoView> demo;
        // The bells' device outlives the workplace that rings them.
        std::unique_ptr<arm::DeviceSound> bells;
        std::unique_ptr<dispatch::Workplace> sim;
        if (o.demo) {
            demo = std::make_unique<arm::DemoView>(std::move(*loaded.scene), fonts, o.caption);
        } else {
            std::string error;
            // The windows stay where the person left them (a capture's are the usual ones every time).
            dispatch::WorkplaceOptions options = o.sim;
            if (options.layouts.empty() && o.capture.empty()) options.layouts = core::find_user_data_directory() / "arm";
            // The simulator's line and the recordings' folder: beside the program unless told.
            if (options.line.empty()) {
                options.line = arm::demo_folder() / "sim-line.json5";
                options.line_default = true; // the line chosen last in «Файл» → «Учебная линия», if any
            }
            if (options.records.empty()) options.records = arm::demo_folder().parent_path() / "arm-records";
            // A real route as the trainer's line. «--route» alone with the route's own folder:
            // the game's folder is the one two levels up (…/ROUTES/<route>).
            options.routes.list = arm::list_routes;
            options.routes.open = arm::open_route;
            if (!options.route.empty() && options.route_root.empty()) {
                const auto folder = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(options.route.data()), options.route.size()));
                std::error_code ignored;
                if (std::filesystem::is_directory(folder, ignored) && folder.has_parent_path() && folder.parent_path().has_parent_path()) {
                    const auto name = folder.filename().u8string();
                    options.route_root = folder.parent_path().parent_path();
                    options.route.assign(reinterpret_cast<const char*>(name.data()), name.size());
                }
            }
            options.connector = [](const dispatch::ServerAsk& ask) -> std::unique_ptr<dispatch::ServerConnection> { return std::make_unique<arm::ServerLink>(ask); };
            // A capture (an automatic run) opens no sound device: its bells ring into a mixer nobody hears.
            bells = std::make_unique<arm::DeviceSound>(o.sound, o.capture.empty());
            options.sound = bells.get();
            {
                std::error_code ignored;
                const auto program = core::program_directory();
                options.trainer_only = !program.empty() && std::filesystem::exists(program / "trainer-only.txt", ignored);
            }
            sim = dispatch::Workplace::open(options, fonts, error);
            if (!sim) {
                std::fprintf(stderr, "openrts-arm: %s\n", error.c_str());
#ifdef _WIN32
                if (o.capture.empty()) {
                    std::wstring wide(static_cast<std::size_t>(MultiByteToWideChar(CP_UTF8, 0, error.c_str(), -1, nullptr, 0)), L'\0');
                    MultiByteToWideChar(CP_UTF8, 0, error.c_str(), -1, wide.data(), static_cast<int>(wide.size()));
                    MessageBoxW(nullptr, wide.c_str(), L"openRTS · АРМ", MB_OK | MB_ICONERROR);
                }
#endif
                status = 2;
            } else {
                glfwSetWindowTitle(window, sim->title().c_str());
            }
        }
        Capture capture;
        const bool capturing = !o.capture.empty();
        if (status == 0 && capturing && !capture.open(o.width, o.height)) {
            std::fputs("openrts-arm: no framebuffer for the capture\n", stderr);
            status = 4;
        }
        // A capture: a few frames for the layout and the windows' sizes to
        // settle, the last one written.
        const int capture_frames = sim ? sim->settle_frames() : 8;
        int frame = 0;
        double last = glfwGetTime();
        const double live_until = sim && capturing ? last + o.live : 0.0;
        std::string shown_title = sim ? sim->title() : std::string();
        // The window's messages: dragged or sized, it stops neither the picture
        // nor the server's connection.
        void* native_window = nullptr;
#ifdef _WIN32
        if (!capturing) native_window = glfwGetWin32Window(window);
#endif
        platform::EventPump events(native_window);
        while (status == 0 && !glfwWindowShouldClose(window)) {
            // The simulator's time runs: a frame each refresh; a scene's lights only blink: a frame each tenth.
            if (capturing || (sim && !glfwGetWindowAttrib(window, GLFW_ICONIFIED))) events.poll(glfwPollEvents);
            else events.poll([] { glfwWaitEventsTimeout(0.1); });
            if (sim) sim->between_frames();
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            if (capturing) {
                io.DisplaySize = {static_cast<float>(o.width), static_cast<float>(o.height)};
                io.DisplayFramebufferScale = {1.0f, 1.0f};
            }
            openrts::ui::narrow_collapsed_windows();
            ImGui::NewFrame();
            const double now = glfwGetTime();
            // --live: the simulator's time runs as in a window, the picture is taken after it.
            const bool live = capturing && now < live_until;
            if (live) glfwWaitEventsTimeout(0.004);
            const bool open = sim ? sim->frame(now, capturing && !live ? 0.0 : now - last, capturing && !live) : demo->frame(now, capturing);
            last = now;
            if (sim && !capturing)
                if (auto wanted = sim->title(); wanted != shown_title) {
                    glfwSetWindowTitle(window, wanted.c_str());
                    shown_title = std::move(wanted);
                }
            if (!capturing && ImGui::IsKeyPressed(ImGuiKey_F11, false)) {
                // The window's own full screen is the OS's; F11 only maximises.
                if (glfwGetWindowAttrib(window, GLFW_MAXIMIZED)) glfwRestoreWindow(window);
                else glfwMaximizeWindow(window);
            }
            ImGui::Render();
            int w = o.width;
            int h = o.height;
            if (capturing) capture.bind();
            else glfwGetFramebufferSize(window, &w, &h);
            glViewport(0, 0, w, h);
            const auto bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
            glClearColor(bg.x, bg.y, bg.z, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if (capturing && !live && ++frame >= capture_frames) {
                const auto rgba = capture.read();
                const auto png = formats::encode_png(static_cast<std::uint32_t>(o.width), static_cast<std::uint32_t>(o.height), rgba);
                std::ofstream out(std::filesystem::path(reinterpret_cast<const char8_t*>(o.capture.c_str())), std::ios::binary);
                out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
                if (!out) {
                    std::fprintf(stderr, "openrts-arm: cannot write %s\n", o.capture.c_str());
                    status = 5;
                } else {
                    std::printf("%s\n", o.capture.c_str());
                }
                // Other consoles' pictures of the same moment still see this one on the server.
                if (o.linger > 0.0) std::this_thread::sleep_for(std::chrono::duration<double>(o.linger));
                break;
            }
            if (!capturing) glfwSwapBuffers(window);
            if (!open) break;
        }
        if (sim) sim->save_layout();
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return status;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    core::Utf8CommandLine command_line(argc, argv);
    Options options;
    if (!parse(argc, argv, options)) {
        usage();
        return 1;
    }
    return run(options);
}

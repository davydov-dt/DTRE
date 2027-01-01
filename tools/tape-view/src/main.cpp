// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-tape: a speed recorder tape opened without the game (docs/tape.md,
// "openrts-tape"). The game's tape window (Ctrl+F9) as a program of its own,
// on OpenGL (never WebGPU), so it runs on any PC with the VC++ runtime: the
// tape as a 3СЛ-2М's paper with the track's profile and the brake journal's
// events, the automatic analysis, the table of the lines (and its CSV), the
// rules. RTS's tapes and openRTS's, with or without an RTS installation.
//
//   openrts-tape                          the newest tape of openRTS's RTS_TAPES (and the RTS installation's)
//   openrts-tape file_trainlog_rts.txt    that tape (its brake journal, _openrts.csv, opens it too, and a tape
//                                         handed in on a server, _trainlog.zip)
//   (a file dropped on the window opens it)
//   openrts-tape file --capture out.png [--size 1600x1000] [--panel findings|table|rules] [--no-panels]
//       [--line N] [--by-time]            a still picture, the line N (from 1) chosen
//   openrts-tape file --findings          the analysis' findings printed, no window
//   openrts-tape file --export-csv out.csv   the table (every column) as CSV, no window
//   --rules file.json5                    the rules from that file (else tape-rules.json5 in the user's folder)
//   --kind freight|passenger|multiple_unit|other   the kind of traffic the rules take the tape for
//                                         (else the brake journal's)

#include <openrts/core/core.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/tape/files.hpp>
#include <openrts/tape/view.hpp>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/text.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#endif

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>
#include <vector>

#ifndef APIENTRY
#define APIENTRY
#endif

namespace {

using namespace openrts;
namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

struct Options {
    std::string file;
    std::string capture;
    int width = 1600;
    int height = 1000;
    std::string rules;
    std::string export_csv;
    bool findings = false;
    bool panels = true;
    bool by_time = false;
    tape::TrainKind kind = tape::TrainKind::unknown;
    std::optional<tape::Panel> panel;
    std::size_t line = 0; // from 1; 0 none
};

void usage() {
    std::fputs("openrts-tape [file] [--rules file.json5] [--kind freight|passenger|multiple_unit|other]\n"
               "openrts-tape file --capture out.png [--size WxH] [--panel findings|table|rules] [--no-panels] [--line N] [--by-time]\n"
               "openrts-tape file --findings | --export-csv out.csv\n",
               stderr);
}

bool parse(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--capture" && more) o.capture = argv[++i];
        else if (a == "--size" && more) {
            const std::string size = argv[++i];
            const auto x = size.find('x');
            if (x == std::string::npos) return false;
            const auto w = std::from_chars(size.data(), size.data() + x, o.width);
            const auto h = std::from_chars(size.data() + x + 1, size.data() + size.size(), o.height);
            if (w.ec != std::errc{} || h.ec != std::errc{} || o.width < 320 || o.height < 240) return false;
        } else if (a == "--rules" && more) o.rules = argv[++i];
        else if (a == "--export-csv" && more) o.export_csv = argv[++i];
        else if (a == "--findings") o.findings = true;
        else if (a == "--no-panels") o.panels = false;
        else if (a == "--by-time") o.by_time = true;
        else if (a == "--kind" && more) {
            o.kind = tape::train_kind_from_id(argv[++i]);
            if (o.kind == tape::TrainKind::unknown) return false;
        }
        else if (a == "--line" && more) o.line = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--panel" && more) {
            const std::string p = argv[++i];
            if (p == "findings") o.panel = tape::Panel::findings;
            else if (p == "table") o.panel = tape::Panel::table;
            else if (p == "rules") o.panel = tape::Panel::rules;
            else return false;
        } else if (!a.empty() && a[0] != '-' && o.file.empty()) o.file = a;
        else return false;
    }
    return true;
}

// The program's own settings (openrts-tape.ini in the user's folder):
// key=value lines. The game's viewer_state.ini is only read (its language).
std::map<std::string, std::string> read_settings(const fs::path& file) {
    std::map<std::string, std::string> out;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (eq != std::string::npos) out[line.substr(0, eq)] = line.substr(eq + 1);
    }
    return out;
}

void write_settings(const fs::path& file, const std::map<std::string, std::string>& values) {
    std::ofstream out(file, std::ios::binary);
    for (const auto& [key, value] : values) out << key << '=' << value << "\n";
}

#ifdef _WIN32
std::wstring wide(const fs::path& path) { return path.wstring(); }

std::optional<fs::path> open_dialog(const fs::path& folder) {
    std::wstring filter = L"Ленты скоростемера (*_trainlog_rts.txt, *_trainlog.zip, *.txt)";
    filter.push_back(L'\0');
    filter += L"*_trainlog_rts.txt;*_trainlog.zip;*.txt";
    filter.push_back(L'\0');
    filter += L"Тормозные журналы openRTS (*_openrts.csv)";
    filter.push_back(L'\0');
    filter += L"*_openrts.csv";
    filter.push_back(L'\0');
    filter += L"Все файлы";
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    std::vector<wchar_t> file(32768, L'\0');
    const std::wstring initial = wide(folder);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFilter = filter.c_str();
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = static_cast<DWORD>(file.size());
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetOpenFileNameW(&dialog)) return std::nullopt;
    return fs::path(file.data());
}

std::optional<fs::path> save_dialog(const fs::path& suggested) {
    std::wstring filter = L"CSV (;)";
    filter.push_back(L'\0');
    filter += L"*.csv";
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    std::vector<wchar_t> file(32768, L'\0');
    const std::wstring name = suggested.filename().wstring();
    std::copy(name.begin(), name.end(), file.begin());
    const std::wstring initial = wide(suggested.parent_path());
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrFilter = filter.c_str();
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = static_cast<DWORD>(file.size());
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    dialog.lpstrDefExt = L"csv";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (!GetSaveFileNameW(&dialog)) return std::nullopt;
    return fs::path(file.data());
}
#endif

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
    [[nodiscard]] std::vector<std::uint8_t> read() const {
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

std::vector<fs::path> dropped; // files dropped on the window since the last frame

GLFWwindow* open_window(const Options& o, const char** glsl) {
    // OpenGL 3.3 core, or 3.0 where the driver has no more.
    const int versions[][2] = {{3, 3}, {3, 0}};
    for (const auto& v : versions) {
        glfwDefaultWindowHints();
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, v[0]);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, v[1]);
        if (v[1] == 3) glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        if (!o.capture.empty()) glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        else glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
        if (GLFWwindow* window = glfwCreateWindow(o.width, o.height, "openRTS · лента скоростемера", nullptr, nullptr)) {
            *glsl = v[1] == 3 ? "#version 330" : "#version 130";
            return window;
        }
    }
    return nullptr;
}

// Without a window: the findings printed, the table written.
int run_checks(const Options& o, tape::TapeViewer& viewer, const fs::path& rules) {
    viewer.load(rules);
    if (!viewer.has_tape()) {
        std::fprintf(stderr, "openrts-tape: %s\n", tr("no tape given"));
        return 2;
    }
    const auto& profile = viewer.profile();
    const char* profile_state = profile.status == tape::TapeProfile::Status::ok               ? "ok"
                                : profile.status == tape::TapeProfile::Status::no_coordinates ? "no coordinates"
                                : profile.status == tape::TapeProfile::Status::not_moved      ? "not moved"
                                                                                              : "empty";
    std::printf("%s: %zu lines, journal %s, kind %s, profile %s (%zu elements), findings %zu\n", tape::utf8(viewer.path().filename()).c_str(),
                viewer.records().size(), viewer.has_journal() ? "yes" : "no", std::string(tape::train_kind_id(viewer.kind())).c_str(),
                profile_state, profile.elements.size(), viewer.findings().size());
    if (o.findings) std::fputs(viewer.findings_text().c_str(), stdout);
    if (!o.export_csv.empty()) {
        std::string error;
        if (!viewer.export_table(tape::from_utf8(o.export_csv), error)) {
            std::fprintf(stderr, "openrts-tape: %s\n", error.c_str());
            return 5;
        }
        std::printf("%s\n", o.export_csv.c_str());
    }
    return 0;
}

int run(const Options& o) {
    const fs::path user = core::find_user_data_directory();
    {
        // The interface's language as the game's (read only).
        const auto state = read_settings(user / "viewer_state.ini");
        const auto it = state.find("language");
        ui::set_ui_language(it != state.end() && it->second == "en" ? ui::UiLanguage::english : ui::UiLanguage::russian);
    }
    const fs::path rules = o.rules.empty() ? user / "tape-rules.json5" : tape::from_utf8(o.rules);
    tape::TapeViewer viewer;
    if (!o.file.empty()) viewer.open(tape::from_utf8(o.file));
    if (o.kind != tape::TrainKind::unknown) viewer.set_kind(o.kind);
    if (o.findings || !o.export_csv.empty()) return run_checks(o, viewer, rules);

    const bool capturing = !o.capture.empty();
    const fs::path settings_file = user / "openrts-tape.ini";
    auto settings = capturing ? std::map<std::string, std::string>{} : read_settings(settings_file);
    viewer.show_panels(capturing ? o.panels : settings.count("panels") == 0 || settings["panels"] != "0");
    if (const auto it = settings.find("hidden"); it != settings.end()) viewer.set_hidden_columns(it->second);
    if (o.panel) viewer.set_panel(*o.panel);
    if (o.by_time) viewer.set_by_time(true);

    if (!glfwInit()) {
        std::fputs("openrts-tape: no GLFW\n", stderr);
        return 3;
    }
    const char* glsl = nullptr;
    GLFWwindow* window = open_window(o, &glsl);
    if (!window) {
        std::fputs("openrts-tape: no OpenGL 3 window\n", stderr);
        glfwTerminate();
        return 3;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    glfwSetDropCallback(window, [](GLFWwindow*, const int count, const char** paths) {
        for (int i = 0; i < count; ++i) dropped.push_back(tape::from_utf8(paths[i]));
    });

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr; // the program's own settings: openrts-tape.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    ui::load_fonts();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl);

    tape::ViewHost host;
    host.own_folder = user / "RTS_TAPES";
    host.rts_root = tape::find_rts_installation(user);
    host.rules_file = rules;
    host.standalone = true;
    host.no_tapes_hint = trf("No tapes found. Drop a tape (..._trainlog_rts.txt) or its brake journal (..._openrts.csv) on this window, or open "
                             "one with the button above. The game writes them in %s; the RTS installation's are in its RTS_TAPES%s.",
                             tape::utf8(host.own_folder).c_str(),
                             host.rts_root.empty() ? tr(" (no RTS installation found)") : (" (" + tape::utf8(host.rts_root / "RTS_TAPES") + ")").c_str());
#ifdef _WIN32
    host.choose_open = [&host] { return open_dialog(host.own_folder); };
    host.choose_export = [](const fs::path& suggested) { return save_dialog(suggested); };
#endif

    int status = 0;
    {
        Capture capture;
        if (capturing && !capture.open(o.width, o.height)) {
            std::fputs("openrts-tape: no framebuffer for the capture\n", stderr);
            status = 4;
        }
        constexpr int capture_frames = 10;
        int frame = 0;
        bool line_given = false;
        std::string shown_title;
        while (status == 0 && !glfwWindowShouldClose(window)) {
            if (capturing) glfwPollEvents();
            else glfwWaitEventsTimeout(0.25); // the tape being written read twice a second
            if (!dropped.empty()) {
                viewer.open(dropped.front());
                dropped.clear();
            }
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            if (capturing) {
                io.DisplaySize = {static_cast<float>(o.width), static_cast<float>(o.height)};
                io.DisplayFramebufferScale = {1.0f, 1.0f};
            }
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::Begin("##openrts_tape", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
            viewer.draw(host);
            ImGui::End();
            // --line: chosen once the tape is read (the first frame reads it).
            if (o.line > 0 && !line_given && viewer.has_tape()) {
                viewer.select_line(o.line - 1);
                line_given = true;
            }
            const std::string title =
                viewer.has_tape() ? "openRTS · " + std::string(tr("speed recorder tape")) + " · " + tape::tape_label(tape::utf8(viewer.path().filename()))
                                  : "openRTS · " + std::string(tr("speed recorder tape"));
            if (!capturing && title != shown_title) {
                glfwSetWindowTitle(window, title.c_str());
                shown_title = title;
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
            if (capturing && ++frame >= capture_frames) {
                const auto rgba = capture.read();
                const auto png = formats::encode_png(static_cast<std::uint32_t>(o.width), static_cast<std::uint32_t>(o.height), rgba);
                std::ofstream out(tape::from_utf8(o.capture), std::ios::binary);
                out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
                if (!out) {
                    std::fprintf(stderr, "openrts-tape: cannot write %s\n", o.capture.c_str());
                    status = 5;
                } else {
                    std::printf("%s\n%s\n", o.capture.c_str(), viewer.report({}).c_str());
                }
                break;
            }
            if (!capturing) glfwSwapBuffers(window);
        }
        if (!capturing) {
            settings["hidden"] = viewer.hidden_columns();
            settings["panels"] = viewer.panels_shown() ? "1" : "0";
            write_settings(settings_file, settings);
        }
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

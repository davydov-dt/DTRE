// openrts-arm: the dispatchers' workstation (АРМ ДСП/ДНЦ), a program of its
// own on OpenGL (docs/native-signalling-implementation.md, "Modules"): it
// never loads WebGPU, so it runs on an office PC.
//
// Today it shows the plan's screens drawn by the consoles' real windows:
//   openrts-arm --demo 01               the АРМ ДСП's main screen, live
//   openrts-arm --demo 17               the switch's legend
//   openrts-arm --demo 01 --capture out.png [--size 1920x1080] [--no-caption]
// The scenes are JSON5 files in arm-demo beside the program.

#include "demo.hpp"

#include <openrts/formats/png_file.hpp>
#include <openrts/ui/text.hpp>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifndef APIENTRY
#define APIENTRY
#endif

namespace {

using namespace openrts;

struct Options {
    std::string sheet = "01";
    std::string capture; // a PNG to write, then quit
    int width = 1920;
    int height = 1080;
    bool caption = true;
    bool list = false;
};

void usage() {
    std::fputs("openrts-arm --demo NN [--capture out.png] [--size WxH] [--no-caption] | --list\n", stderr);
}

bool parse(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--demo" && more) o.sheet = argv[++i];
        else if (a == "--capture" && more) o.capture = argv[++i];
        else if (a == "--size" && more) {
            const std::string size = argv[++i];
            const auto x = size.find('x');
            if (x == std::string::npos) return false;
            const auto w = std::from_chars(size.data(), size.data() + x, o.width);
            const auto h = std::from_chars(size.data() + x + 1, size.data() + size.size(), o.height);
            if (w.ec != std::errc{} || h.ec != std::errc{} || o.width < 320 || o.height < 240) return false;
        } else if (a == "--no-caption") o.caption = false;
        else if (a == "--list") o.list = true;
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
    const auto folder = arm::demo_folder();
    if (o.list) {
        for (const auto& s : arm::demo_sheets(folder)) std::printf("%s\n", s.c_str());
        return 0;
    }
    ui::set_ui_language(ui::UiLanguage::russian);
    auto loaded = arm::load_scene(folder, o.sheet);
    if (!loaded.scene) {
        std::fprintf(stderr, "openrts-arm: %s\n", loaded.error.c_str());
        return 2;
    }
    if (!glfwInit()) {
        std::fputs("openrts-arm: no GLFW\n", stderr);
        return 3;
    }
    const std::string title = loaded.scene->console.title.empty() ? std::string("openRTS · АРМ") : loaded.scene->console.title;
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
    io.IniFilename = nullptr; // the demo's layout is its own every run
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    const auto fonts = dispatch::load_fonts();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl);

    int status = 0;
    {
        arm::DemoView view(std::move(*loaded.scene), fonts, o.caption);
        Capture capture;
        const bool capturing = !o.capture.empty();
        if (capturing && !capture.open(o.width, o.height)) {
            std::fputs("openrts-arm: no framebuffer for the capture\n", stderr);
            status = 4;
        }
        // A capture: a few frames for the layout and the windows' sizes to
        // settle, the last one written.
        const int capture_frames = 8;
        int frame = 0;
        while (status == 0 && !glfwWindowShouldClose(window)) {
            if (capturing) glfwPollEvents();
            else glfwWaitEventsTimeout(0.1); // lights blink: a frame each tenth
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            if (capturing) {
                io.DisplaySize = {static_cast<float>(o.width), static_cast<float>(o.height)};
                io.DisplayFramebufferScale = {1.0f, 1.0f};
            }
            ImGui::NewFrame();
            const bool open = view.frame(glfwGetTime(), capturing);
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
            if (capturing && ++frame >= capture_frames) {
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
                break;
            }
            if (!capturing) glfwSwapBuffers(window);
            if (!open) break;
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
    Options options;
    if (!parse(argc, argv, options)) {
        usage();
        return 1;
    }
    return run(options);
}

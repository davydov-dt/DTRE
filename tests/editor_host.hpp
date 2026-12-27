#pragma once

// The map editor's shell in a test: its windows drawn without a screen and
// clicked, its MCP server called as an AI calls it.

#include <openrts/assets/route_content.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/http_server.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>

namespace openrts::tests {

// What ImGui frees is overwritten first: a pointer kept to it falls at once,
// not once in forty runs. Before the first CreateContext().
inline void overwrite_freed_imgui() {
    constexpr std::size_t head = 16;
    ImGui::SetAllocatorFunctions(
        [](const std::size_t size, void*) -> void* {
            auto* bytes = static_cast<std::byte*>(std::malloc(size + head));
            if (!bytes) return nullptr;
            std::memcpy(bytes, &size, sizeof size);
            return bytes + head;
        },
        [](void* pointer, void*) {
            if (!pointer) return;
            auto* bytes = static_cast<std::byte*>(pointer) - head;
            std::size_t size = 0;
            std::memcpy(&size, bytes, sizeof size);
            std::memset(pointer, 0xDD, size);
            std::free(bytes);
        });
}

// A port nothing listens on now. One made up may be another program's, whose
// answers are then taken for the editor's (Windows' remote management on
// 47001, on the build server).
[[nodiscard]] inline std::uint16_t free_port() {
    mcp::HttpServer server;
    std::string error;
    return server.start(0, [](const mcp::HttpRequest&) { return mcp::HttpResponse{}; }, error) ? server.port() : std::uint16_t{0};
}

struct Editor {
    static constexpr const char* token = "editor-test";
    // What a check of the harness itself says (the test's check()).
    std::function<void(bool, const std::string&)> check;
    core::Vfs vfs;
    std::shared_ptr<assets::RouteContent> content;
    editor::Bridge bridge;
    std::unique_ptr<editor::Host> host;
    std::uint16_t port = 0;
    std::int32_t camera_tile = 0;
    ImVec2 display{1600.0f, 900.0f};
    bool resizing = false; // the window another height with every frame
    std::function<void()> amid; // between the dock space and the windows
    editor::Commands asked; // the last ones with something in them
    bool session = false;   // Play runs

    void step(const int frames = 1) {
        for (int i = 0; i < frames; ++i) {
            auto& io = ImGui::GetIO();
            if (resizing) display.y += ImGui::GetFrameCount() % 2 ? 2.0f : -2.0f;
            io.DisplaySize = display;
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            editor::FrameState state;
            state.route_content = content;
            state.route = "a route";
            state.edit_camera.valid = true;
            state.edit_camera.origin.tile_x = camera_tile;
            state.edit_camera.eye = {12.0f, 30.0f, -7.0f};
            state.session = session;
            host->begin_frame(state);
            host->poll();
            if (amid) amid();
            host->end_frame(&vfs);
            ImGui::Render();
            auto commands = host->take_commands();
            if (commands.quit || !commands.restart_route.empty()) asked = std::move(commands);
        }
    }
    // A tool's answer; the frames go on meanwhile.
    [[nodiscard]] std::string call(const std::string& tool, const std::string& arguments) {
        mcp::HttpRequest request{.method = "POST", .target = "/mcp", .headers = {{"Authorization", std::string("Bearer ") + token},
                                                                                 {"Content-Type", "application/json"},
                                                                                 {"Accept", "application/json, text/event-stream"}}};
        request.body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + tool + R"(","arguments":)" + arguments + "}}";
        auto answer = std::async(std::launch::async, [this, request] {
            mcp::HttpResponse response;
            std::string error;
            return mcp::http_exchange(port, request, response, error) ? response.body : "no answer: " + error;
        });
        while (answer.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) step();
        return answer.get();
    }
    void made(const std::string& tool, const std::string& arguments) {
        const auto said = call(tool, arguments);
        check(said.find("\"isError\": false") != std::string::npos,
              tool + ": " + said.substr(0, 400));
    }
    void key(const ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        step(2);
        ImGui::GetIO().AddKeyEvent(key, false);
        step(2);
    }
    // The id's item pressed, as from the keyboard.
    void press(const ImGuiID id) {
        ImGui::ActivateItemByID(id);
        step(3);
    }
    // File > a menu's entry, and what is in it.
    void file_menu(const char* entry, const std::string& in = {}) { menu("File", entry, in); }
    void menu(const char* top, const char* entry, const std::string& in = {}) {
        const auto* bar = ImGui::FindWindowByName("##MainMenuBar");
        check(bar != nullptr, "the menu bar");
        if (!bar) return;
        press(ImHashStr(ui::tr(top), 0, ImHashStr("##MenuBar", 0, bar->ID)));
        const auto* menu = ImGui::FindWindowByName("###Menu_00");
        check(menu && menu->WasActive, std::string(top) + " opens");
        if (!menu) return;
        press(ImHashStr(entry, 0, menu->ID));
        if (in.empty()) return;
        const auto* inner = ImGui::FindWindowByName("###Menu_01");
        check(inner && inner->WasActive, std::string(entry) + " opens");
        if (inner) press(ImHashStr(in.c_str(), 0, inner->ID));
    }
    [[nodiscard]] static ImGuiWindow* dialog(const char* name) {
        auto* window = ImGui::FindWindowByName(name);
        return window && window->WasActive ? window : nullptr;
    }
    // A dialog's button by its English name.
    void button(const char* name, const char* english) {
        const auto* window = dialog(name);
        check(window != nullptr, std::string(name) + " is up for " + english);
        if (window) press(ImHashStr(ui::tr(english), 0, window->ID));
    }
    [[nodiscard]] bool asks() const { return dialog("###close_editor") != nullptr; }
    // editor_state with no spaces and no quotes: id:Unsaved_a,...
    [[nodiscard]] std::string state() {
        std::string text;
        for (const char c : call("editor_state", "{}"))
            if (c != ' ' && c != '"' && c != '\\') text += c;
        return text;
    }
    // Till the build the opening (or a save) began has ended and the live
    // world is on.
    void settle(const bool world = true) {
        for (int i = 0; i < 1000; ++i) {
            step();
            const auto now = i % 20 == 19 ? state() : std::string();
            if (now.find("building:false") != std::string::npos && (!world || now.find("objects:{active:true") != std::string::npos)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(false, "the editor settles: " + state().substr(0, 1500));
    }
};

} // namespace openrts::tests

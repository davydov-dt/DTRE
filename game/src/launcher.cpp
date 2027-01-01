// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "launcher.hpp"
#include "mp_schedule.hpp"
#include "mp_rooms.hpp"
#include "update.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <future>
#include <random>
#include <thread>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#endif

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <imgui_internal.h>
#endif

#ifdef OPENRTS_HAS_WGPU
#include <webgpu/webgpu.h>
#endif

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/activity.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/train_path.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/model_renderer.hpp>
#include <openrts/renderer/webgpu_context.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "consist_editor.hpp"
#include "scenario_editor.hpp"
#include "controls_help.hpp"
#include "file_dialog.hpp"
#include "frame_limiter.hpp"
#include "brake_settings_ui.hpp"
#include "graphics_presets_ui.hpp"
#include "sound_extras_ui.hpp"
#include "graphics_quality.hpp"
#include "graphics_settings.hpp"
#include "key_layout.hpp"
#include "menu_style.hpp"
#include "rts_config.hpp"
#include "ui_fonts.hpp"
#include "ui_slider.hpp"
#include "ui_text.hpp"
#include <openrts/renderer/bc7.hpp>

#include "exit_codes.hpp"
#include "account.hpp"
#include "consist_editor.hpp"
#include "menu/ui_image.hpp"
#include "viewer_state.hpp"
#include "window_mode.hpp"
#include "window_viewer.hpp"

namespace openrts::game {
namespace {

#ifdef OPENRTS_HAS_WGPU
// The menu's backdrop where no screenshot is shown: the radial gradient from
// the mockup (centre #292929, edges #060606, glowing right of the middle).
struct RadialBackdrop {
    WGPURenderPipeline gamma = nullptr;
    WGPURenderPipeline linear = nullptr;

    ~RadialBackdrop() { release(); }

    void release() {
        if (gamma) wgpuRenderPipelineRelease(gamma);
        if (linear) wgpuRenderPipelineRelease(linear);
        gamma = nullptr;
        linear = nullptr;
    }

    void create(const WGPUDevice device, const WGPUTextureFormat format) {
        release();
        constexpr const char* wgsl = R"(
override linear: f32 = 0.0;
struct Out {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
};
@vertex fn vs_main(@builtin(vertex_index) index: u32) -> Out {
    var corners = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));
    let p = corners[index];
    var out: Out;
    out.position = vec4f(p, 0.0, 1.0);
    out.uv = vec2f(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return out;
}
@fragment fn fs_main(input: Out) -> @location(0) vec4f {
    let centre = vec2f(1242.35 / 1920.0, 0.5);
    let radius = vec2f(1129.41 / 1920.0, 0.5);
    let d = (input.uv - centre) / radius;
    let t = clamp(length(d), 0.0, 1.0);
    var c = mix(vec3f(41.0 / 255.0), vec3f(6.0 / 255.0), t);
    if (linear > 0.5) {
        c = pow(c, vec3f(2.2));
    }
    return vec4f(c, 1.0);
}
)";
        const WGPUShaderSourceWGSL source{.chain = {.sType = WGPUSType_ShaderSourceWGSL},
                                          .code = {.data = wgsl, .length = WGPU_STRLEN}};
        const WGPUShaderModuleDescriptor shader_descriptor{.nextInChain = &source.chain};
        const auto shader = wgpuDeviceCreateShaderModule(device, &shader_descriptor);
        const WGPUPipelineLayoutDescriptor layout_descriptor{.bindGroupLayoutCount = 0, .bindGroupLayouts = nullptr};
        const auto layout = wgpuDeviceCreatePipelineLayout(device, &layout_descriptor);
        constexpr WGPUStencilFaceState keep{.compare = WGPUCompareFunction_Always,
                                            .failOp = WGPUStencilOperation_Keep,
                                            .depthFailOp = WGPUStencilOperation_Keep,
                                            .passOp = WGPUStencilOperation_Keep};
        const WGPUDepthStencilState depth{.format = renderer::depth_format,
                                          .depthWriteEnabled = WGPUOptionalBool_False,
                                          .depthCompare = WGPUCompareFunction_Always,
                                          .stencilFront = keep,
                                          .stencilBack = keep,
                                          .stencilReadMask = ~0u,
                                          .stencilWriteMask = ~0u};
        const WGPUColorTargetState target{.format = format, .writeMask = WGPUColorWriteMask_All};
        const auto make = [&](const double linear_value) {
            const WGPUConstantEntry entry{.key = {.data = "linear", .length = WGPU_STRLEN}, .value = linear_value};
            const WGPUFragmentState fragment{.module = shader,
                                             .entryPoint = {.data = "fs_main", .length = WGPU_STRLEN},
                                             .constantCount = 1,
                                             .constants = &entry,
                                             .targetCount = 1,
                                             .targets = &target};
            const WGPURenderPipelineDescriptor descriptor{
                .layout = layout,
                .vertex = {.module = shader, .entryPoint = {.data = "vs_main", .length = WGPU_STRLEN}},
                .primitive = {.topology = WGPUPrimitiveTopology_TriangleList, .cullMode = WGPUCullMode_None},
                .depthStencil = &depth,
                .multisample = renderer::scene_multisample(),
                .fragment = &fragment,
            };
            return wgpuDeviceCreateRenderPipeline(device, &descriptor);
        };
        gamma = make(0.0);
        linear = make(1.0);
        wgpuPipelineLayoutRelease(layout);
        wgpuShaderModuleRelease(shader);
    }

    void draw(const WGPURenderPassEncoder pass, const bool linear_frame) const {
        const auto pipeline = linear_frame ? linear : gamma;
        if (!pipeline) return;
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    }
};
#endif

#ifdef _WIN32
// MVer = 1 in RTS's registry key (core::registry_mver) by reg.exe with an
// administrator's rights: Windows asks for them; then a wait for it.
void set_mver_elevated() {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof info;
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = L"reg.exe";
    info.lpParameters = L"add \"HKLM\\SOFTWARE\\Microsoft\\Microsoft Games\\Train Simulator\\1.0\" /v MVer /t REG_DWORD /d 1 /f /reg:32";
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info) || info.hProcess == nullptr) return;
    WaitForSingleObject(info.hProcess, 15000);
    CloseHandle(info.hProcess);
}
#endif

// A greyed note under a setting, wrapped at the window's (or the column's)
// edge: the long ones ran past it (testers 2026-11-30, the start menu and
// the settings cut at their edges).
void disabled_note(const char* text) {
#ifdef OPENRTS_HAS_IMGUI
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
#else
    (void)text;
#endif
}

namespace fs = std::filesystem;
using viewer::remember;
using viewer::remembered;
using viewer::tr;
using viewer::trf;

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

[[nodiscard]] bool is_installation(const fs::path& path) {
    std::error_code error;
    return !path.empty() && fs::is_directory(path / "ROUTES", error);
}

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

[[nodiscard]] int remembered_int(const char* key, const int fallback) {
    const auto value = remembered(key);
    if (!value) return fallback;
    try {
        return std::stoi(*value);
    } catch (...) {
        return fallback;
    }
}

[[nodiscard]] float remembered_float(const char* key, const float fallback) {
    const auto value = remembered(key);
    if (!value) return fallback;
    try {
        return std::stof(*value);
    } catch (...) {
        return fallback;
    }
}

#ifdef _WIN32
[[nodiscard]] std::wstring wide_text(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(std::max(size, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

// A free port on 127.0.0.1 for the room's local server (the relay carries
// the guests; nothing listens outside this computer).
[[nodiscard]] std::uint16_t free_local_port() {
    static bool started = false;
    if (!started) {
        WSADATA data{};
        started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return 0;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    std::uint16_t port = 0;
    if (::bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0) {
        sockaddr_in chosen{};
        int length = sizeof chosen;
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&chosen), &length) == 0) port = ntohs(chosen.sin_port);
    }
    closesocket(s);
    return port;
}

[[nodiscard]] bool local_port_open(const std::uint16_t port) {
    if (port == 0) return false;
    const SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    const bool open = ::connect(s, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
    closesocket(s);
    return open;
}

[[nodiscard]] std::string random_host_token() {
    std::random_device random;
    std::uint8_t bytes[16]{};
    for (auto& byte : bytes) byte = static_cast<std::uint8_t>(random() & 0xFFu);
    char text[33]{};
    for (std::size_t i = 0; i < sizeof bytes; ++i) std::snprintf(text + i * 2, sizeof text - i * 2, "%02x", bytes[i]);
    return text;
}

// Writes one RCDATA resource of the running program to `file` (once; a file
// of the same size is kept). The resource ids are CMake's: 101/102 the DLL
// hosts, 103 openrts-server.exe.
[[nodiscard]] bool write_resource_file(const int id, const fs::path& file) {
    const auto module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!resource) return false;
    const auto size = SizeofResource(module, resource);
    const auto loaded = LoadResource(module, resource);
    const auto* bytes = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
    if (!bytes || size == 0) return false;
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    if (error) return false;
    if (fs::is_regular_file(file, error) && fs::file_size(file, error) == size) return true;
    const auto temporary = file.parent_path() / (file.filename().wstring() + L".tmp." + std::to_wstring(GetCurrentProcessId()));
    const HANDLE output = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(output, bytes, size, &written, nullptr) && written == size;
    CloseHandle(output);
    if (!ok) {
        fs::remove(temporary, error);
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (fs::is_regular_file(file, error) && fs::file_size(file, error) == size) {
            fs::remove(temporary, error);
            return true;
        }
        fs::remove(temporary, error);
        return false;
    }
    return true;
}

// openrts-server.exe embedded in the game (resource 103). Beside the game is
// preferred: its PACKS and runtime DLLs are there. A read-only game folder
// falls back to the user data folder with the DLLs, PACKS and DLL hosts
// copied beside the extracted server.
[[nodiscard]] fs::path extract_embedded_server(const fs::path& exe_dir) {
    const auto module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(103), MAKEINTRESOURCEW(10));
    if (!resource) return {};
    const auto size = SizeofResource(module, resource);
    if (size == 0) return {};
    const auto name = L"openrts-server-" + std::to_wstring(size) + L".exe";
    const auto extract_dllhosts = [](const fs::path& folder) {
        (void)write_resource_file(101, folder / L"openrts-dllhost32.exe");
        (void)write_resource_file(102, folder / L"openrts-dllhost64.exe");
    };
    if (write_resource_file(103, exe_dir / name)) {
        extract_dllhosts(exe_dir);
        return exe_dir / name;
    }
    const auto folder = viewer::user_data_directory() / L"server";
    if (!write_resource_file(103, folder / name)) return {};
    extract_dllhosts(folder);
    std::error_code error;
    // What the extracted server needs beside it: the WebGPU runtime, the
    // MinGW (local development) or MSVC (win81: 14.44 + UCRT) runtime.
    const auto runtime_dll = [](const std::wstring& name) {
        if (name.rfind(L"api-ms-win-", 0) == 0) return true;
        for (const auto* known : {L"wgpu_native.dll", L"wasmtime.dll", L"openxr_loader.dll", L"libgcc_s_seh-1.dll", L"libstdc++-6.dll",
                                   L"libwinpthread-1.dll", L"libssp-0.dll", L"vcruntime140.dll", L"vcruntime140_1.dll",
                                   L"vcruntime140_threads.dll", L"msvcp140.dll", L"msvcp140_1.dll", L"msvcp140_2.dll",
                                   L"msvcp140_atomic_wait.dll", L"msvcp140_codecvt_ids.dll", L"concrt140.dll", L"vccorlib140.dll",
                                   L"ucrtbase.dll"})
            if (name == known) return true;
        return false;
    };
    for (fs::directory_iterator it(exe_dir, error), end; !error && it != end; it.increment(error)) {
        std::error_code entry_error;
        if (!it->is_regular_file(entry_error)) continue;
        const auto name = it->path().filename().wstring();
        if (!runtime_dll(name)) continue;
        const auto target = folder / name;
        if (fs::is_regular_file(target, entry_error) && fs::file_size(target, entry_error) == it->file_size(entry_error)) continue;
        fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, entry_error);
    }
    const auto packs = exe_dir / L"PACKS";
    if (fs::is_directory(packs, error)) {
        const auto target = folder / L"PACKS";
        fs::create_directories(target, error);
        for (fs::directory_iterator it(packs, error), end; !error && it != end; it.increment(error)) {
            std::error_code entry_error;
            if (!it->is_regular_file(entry_error)) continue;
            const auto destination = target / it->path().filename();
            if (fs::is_regular_file(destination, entry_error) && fs::file_size(destination, entry_error) == it->file_size(entry_error))
                continue;
            fs::copy_file(it->path(), destination, fs::copy_options::overwrite_existing, entry_error);
        }
    }
    return folder / name;
}
#endif

// A command-line argument for CreateProcess (the C runtime's parsing).
[[nodiscard]] std::string quoted(const std::string& argument) {
    if (!argument.empty() && argument.find_first_of(" \t\"") == std::string::npos) return argument;
    std::string out = "\"";
    std::size_t slashes = 0;
    for (const char c : argument) {
        if (c == '\\') {
            ++slashes;
            continue;
        }
        if (c == '"') out.append(slashes * 2 + 1, '\\');
        else out.append(slashes, '\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, '\\');
    out += '"';
    return out;
}

// Text without the spaces around it.
[[nodiscard]] std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// The characters (not the bytes) of UTF-8 text.
[[nodiscard]] std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](const char c) { return (static_cast<unsigned char>(c) & 0xC0u) != 0x80u; }));
}

// A list kept in viewer_state.ini as one value: "a;b;c".
[[nodiscard]] std::vector<std::string> split_list(const std::string& text) {
    std::vector<std::string> list;
    std::size_t from = 0;
    while (from <= text.size()) {
        const auto end = (std::min)(text.find(';', from), text.size());
        if (auto item = trimmed(text.substr(from, end - from)); !item.empty()) list.push_back(std::move(item));
        from = end + 1;
    }
    return list;
}

[[nodiscard]] std::string join_list(const std::vector<std::string>& list) {
    std::string text;
    for (const auto& item : list) text += (text.empty() ? "" : ";") + item;
    return text;
}

template <std::size_t N>
void set_text(std::array<char, N>& buffer, const std::string& text) {
    buffer.fill(0);
    std::copy_n(text.begin(), (std::min)(text.size(), N - 1), buffer.begin());
}

constexpr const char* season_keys[] = {"spring", "summer", "autumn", "winter"};
constexpr const char* season_names[] = {"Spring", "Summer", "Autumn", "Winter"};
// RTS's three, then openRTS's thunderstorm (rain with lightning).
constexpr const char* weather_keys[] = {"clear", "snow", "rain", "storm"};
constexpr const char* weather_names[] = {"Clear", "Snow", "Rain", "Thunderstorm"};
constexpr const char* start_names[] = {"Running", "Switched on", "Cold"};
// Where the player starts (--spawn); the last one: no train, a flight over the route.
constexpr const char* spawn_names[] = {"In the cab", "Beside the car", "Above the train", "No train (fly over the route)"};
constexpr const char* spawn_keys[] = {"cab", "car", "above", "none"};
constexpr int beside_the_car = 1;
constexpr int no_train = 3;

// The menu's tabs, remembered by their keys.
// info: the version, the project's links and the keys (until 2026-11-14 a
// Controls tab of the keys alone, remembered as "controls").
enum class Tab { single, network, settings, graphics, info };
constexpr const char* tab_keys[] = {"single", "network", "settings", "graphics", "info"};
constexpr int tab_count = static_cast<int>(std::size(tab_keys));

// How far the running game got in joining a server: its "status:" lines in
// openrts.log (viewer/src/main.cpp, report_status).
enum class NetStep { none, connecting, waiting, loading, playing, failed };

// Who joins: a driver, or the dispatcher's console (an openRTS server).
constexpr const char* net_role_names[] = {"Driver", "Dispatcher (console)"};
constexpr const char* net_role_keys[] = {"driver", "dispatcher"};
constexpr int net_role_dispatcher = 1;
// The dispatcher's console in the game waits until the server is done, as
// rts_server.exe with its own console (the user's call, 2026-11-09): the
// choice is hidden, the viewer keeps --mp-console.
constexpr bool console_role_shown = false;

constexpr std::size_t nick_limit = 15;  // RTS takes a nick of 1 to 15 characters (docs/net.md)
constexpr std::size_t servers_kept = 8; // the servers joined before

#ifdef OPENRTS_HAS_IMGUI
// The menu's look, pushed around its window only: the home page's dark cards
// with their light hairline and big rounded corners, white accents, no blue.
class MenuStyle {
public:
    MenuStyle() {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24.0f, 18.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {12.0f, 7.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {10.0f, 8.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 22.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 18.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 8.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {10.0f, 7.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_TabRounding, 10.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 22.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
        colour(ImGuiCol_WindowBg, {0.039f, 0.047f, 0.063f, 1.0f});
        colour(ImGuiCol_ChildBg, {0.090f, 0.094f, 0.110f, 1.0f});
        colour(ImGuiCol_PopupBg, {0.090f, 0.094f, 0.110f, 0.99f});
        colour(ImGuiCol_TitleBg, {0.090f, 0.094f, 0.110f, 1.0f});
        colour(ImGuiCol_TitleBgActive, {0.118f, 0.125f, 0.145f, 1.0f});
        colour(ImGuiCol_Border, {1.0f, 1.0f, 1.0f, 0.12f});
        colour(ImGuiCol_FrameBg, {1.0f, 1.0f, 1.0f, 0.05f});
        colour(ImGuiCol_FrameBgHovered, {1.0f, 1.0f, 1.0f, 0.09f});
        colour(ImGuiCol_FrameBgActive, {1.0f, 1.0f, 1.0f, 0.13f});
        colour(ImGuiCol_Header, {1.0f, 1.0f, 1.0f, 0.10f});
        colour(ImGuiCol_HeaderHovered, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_HeaderActive, {1.0f, 1.0f, 1.0f, 0.18f});
        colour(ImGuiCol_Button, {1.0f, 1.0f, 1.0f, 0.08f});
        colour(ImGuiCol_ButtonHovered, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_ButtonActive, {1.0f, 1.0f, 1.0f, 0.20f});
        colour(ImGuiCol_CheckMark, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_SliderGrab, {0.82f, 0.84f, 0.88f, 1.0f});
        colour(ImGuiCol_SliderGrabActive, {1.0f, 1.0f, 1.0f, 1.0f});
        colour(ImGuiCol_TableHeaderBg, {0.10f, 0.105f, 0.12f, 1.0f});
        colour(ImGuiCol_TableRowBg, {0.0f, 0.0f, 0.0f, 0.0f});
        colour(ImGuiCol_TableRowBgAlt, {1.0f, 1.0f, 1.0f, 0.03f});
        colour(ImGuiCol_Separator, {1.0f, 1.0f, 1.0f, 0.09f});
        colour(ImGuiCol_Text, {0.961f, 0.969f, 0.980f, 1.0f});
        colour(ImGuiCol_TextDisabled, {0.620f, 0.643f, 0.690f, 1.0f});
        colour(ImGuiCol_Tab, {0.08f, 0.085f, 0.10f, 1.0f});
        colour(ImGuiCol_TabHovered, {1.0f, 1.0f, 1.0f, 0.10f});
        colour(ImGuiCol_TabSelected, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_TabSelectedOverline, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_TabDimmed, {0.08f, 0.085f, 0.10f, 1.0f});
        colour(ImGuiCol_TabDimmedSelected, {1.0f, 1.0f, 1.0f, 0.14f});
        colour(ImGuiCol_TabDimmedSelectedOverline, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_TextSelectedBg, {1.0f, 1.0f, 1.0f, 0.25f});
        colour(ImGuiCol_NavCursor, {1.0f, 1.0f, 1.0f, 0.85f});
        colour(ImGuiCol_ScrollbarBg, {0.0f, 0.0f, 0.0f, 0.18f});
        colour(ImGuiCol_ScrollbarGrab, {1.0f, 1.0f, 1.0f, 0.18f});
        colour(ImGuiCol_ScrollbarGrabHovered, {1.0f, 1.0f, 1.0f, 0.28f});
        colour(ImGuiCol_ScrollbarGrabActive, {1.0f, 1.0f, 1.0f, 0.38f});
        colour(ImGuiCol_PlotHistogram, {0.96f, 0.97f, 0.98f, 1.0f});
        colour(ImGuiCol_DragDropTarget, {0.96f, 0.97f, 0.98f, 0.90f});
        colour(ImGuiCol_ModalWindowDimBg, {0.02f, 0.025f, 0.035f, 0.78f});
    }
    ~MenuStyle() {
        ImGui::PopStyleColor(colours_);
        ImGui::PopStyleVar(14);
    }
    MenuStyle(const MenuStyle&) = delete;
    MenuStyle& operator=(const MenuStyle&) = delete;

private:
    void colour(const ImGuiCol which, const ImVec4& value) {
        ImGui::PushStyleColor(which, value);
        ++colours_;
    }
    int colours_ = 0;
};

// A row of a form: the label on the left, the control filling the rest.
void form_row(const char* label) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-FLT_MIN);
}

[[nodiscard]] bool begin_form(const char* id, const float label_width) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed, label_width);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// What a choice means, on the screen under it (dim, wrapped), not only in a
// tooltip.
void hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// Something to fix before going on (white and bold, wrapped).
void warning(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.961f, 0.969f, 0.980f, 1.0f});
    auto* font = ui::bold_text_font() ? ui::bold_text_font() : ui::button_font();
    if (font) ImGui::PushFont(font);
    ImGui::TextWrapped("%s", text);
    if (font) ImGui::PopFont();
    ImGui::PopStyleColor();
}

// A section heading in the home cards' Montserrat face.
void section_title(const char* text) {
    auto* font = ui::button_font();
    if (font) ImGui::PushFont(font);
    ImGui::SeparatorText(text);
    if (font) ImGui::PopFont();
}

constexpr auto panel_flags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;

// --- The menu's own look (the mockup): dark cards on a dimmed photograph,
// Montserrat for names and numbers, Onest for the smaller lines. ---
constexpr ImU32 rgb(const int r, const int g, const int b, const int a = 255) {
    return IM_COL32(r, g, b, a);
}
constexpr ImU32 card_fill = rgb(23, 24, 28);
constexpr ImU32 card_fill_hover = rgb(30, 32, 38);
constexpr ImU32 card_line = rgb(255, 255, 255, 22);
constexpr ImU32 card_line_hover = rgb(255, 255, 255, 60);
constexpr ImU32 white = rgb(245, 247, 250);
constexpr ImU32 grey = rgb(158, 164, 176);
constexpr ImU32 dim = rgb(116, 122, 134);

struct Rect {
    ImVec2 min, max;
    [[nodiscard]] float width() const { return max.x - min.x; }
    [[nodiscard]] float height() const { return max.y - min.y; }
    [[nodiscard]] ImVec2 centre() const { return {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f}; }
};

[[nodiscard]] float menu_scale() {
    const auto size = ImGui::GetIO().DisplaySize;
    return (std::min)(size.x / 1920.0f, size.y / 1080.0f);
}

void label(ImDrawList* draw, ImFont* font, const float size, const ImVec2 at, const ImU32 colour, const std::string& text) {
    if (font && size > 0.0f) draw->AddText(font, size, at, colour, text.c_str());
}

[[nodiscard]] ImVec2 label_size(ImFont* font, const float size, const std::string& text) {
    if (!font) return {0.0f, 0.0f};
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
}

void label_right(ImDrawList* draw, ImFont* font, const float size, const float right, const float y, const ImU32 colour,
                 const std::string& text) {
    draw->AddText(font, size, {right - label_size(font, size, text).x, y}, colour, text.c_str());
}

// The text's middle on `centre`: the mockup's circles and buttons.
void label_centered(ImDrawList* draw, ImFont* font, const float size, const ImVec2 centre, const ImU32 colour,
                    const std::string& text) {
    const auto measured = label_size(font, size, text);
    draw->AddText(font, size, {centre.x - measured.x * 0.5f, centre.y - measured.y * 0.5f}, colour, text.c_str());
}

// The menu's dropdown: one rounded frame with a thin chevron, not ImGui's
// separate square arrow button with its chunky filled triangle.
[[nodiscard]] bool begin_menu_combo(const char* label, const char* preview) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::CalcItemWidth();
    const float height = ImGui::GetFrameHeight();
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool open = ImGui::BeginCombo(label, "", ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_CustomPreview);
    const bool hot = ImGui::IsItemHovered();
    const Rect box{pos, {pos.x + width, pos.y + height}};
    const float font_size = ImGui::GetFontSize();
    const float arrow_room = font_size * 0.9f;
    const float arrow_x = box.max.x - style.FramePadding.x - arrow_room * 0.5f;
    const float arrow_y = box.centre().y;
    const float half = font_size * 0.22f;
    const float depth = font_size * 0.16f;
    const ImU32 text_colour = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 arrow_colour = ImGui::GetColorU32(ImGuiCol_Text, open || hot ? 1.0f : 0.65f);
    if (preview && preview[0] != '\0') {
        const float text_x = box.min.x + style.FramePadding.x;
        const float clip_right = arrow_x - half - style.FramePadding.x * 0.5f;
        draw->PushClipRect({text_x, box.min.y}, {clip_right, box.max.y}, true);
        draw->AddText(ImGui::GetFont(), font_size, {text_x, box.min.y + style.FramePadding.y}, text_colour, preview);
        draw->PopClipRect();
    }
    const ImVec2 points[3] = {{arrow_x - half, arrow_y + (open ? depth : -depth)},
                              {arrow_x, arrow_y + (open ? -depth : depth)},
                              {arrow_x + half, arrow_y + (open ? depth : -depth)}};
    draw->AddPolyline(points, 3, arrow_colour, ImDrawFlags_None, (std::max)(1.25f, font_size * 0.085f));
    return open;
}

[[nodiscard]] bool menu_combo(const char* label, int* current, const char* const items[], const int count) {
    const char* preview = current && *current >= 0 && *current < count ? items[*current] : "";
    if (!begin_menu_combo(label, preview)) return false;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        const bool selected = current && *current == i;
        if (ImGui::Selectable(items[i], selected)) {
            if (current) *current = i;
            changed = true;
        }
        if (selected) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
    }
    ImGui::EndCombo();
    return changed;
}


ImU32 mix_colour(const ImU32 from, const ImU32 to, const float t) {
    const auto a = ImGui::ColorConvertU32ToFloat4(from);
    const auto b = ImGui::ColorConvertU32ToFloat4(to);
    return ImGui::ColorConvertFloat4ToU32(
        {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t});
}

// The mockup's arrow, traced from its 13x13 SVG: one filled shape, not a
// line with a separate open head.
void arrow_up_right(ImDrawList* draw, const ImVec2 centre, const float size, const ImU32 colour, const float thickness) {
    (void)thickness;
    constexpr float box = 13.0f;
    constexpr ImVec2 outline[] = {
        {1.248f, 12.0478f}, {0.0f, 10.7998f}, {8.856f, 1.9438f}, {1.32f, 2.7598f}, {1.176f, 0.983804f},
        {12.048f, -0.000196457f}, {11.064f, 10.8958f}, {9.288f, 10.7278f}, {10.104f, 3.1918f},
    };
    ImVec2 points[9];
    const auto scale = size / box;
    const auto origin = ImVec2{centre.x - 6.024f * scale, centre.y - 6.024f * scale};
    for (int i = 0; i < 9; ++i) {
        points[i] = {origin.x + outline[i].x * scale, origin.y + outline[i].y * scale};
    }
    draw->AddConcavePolyFilled(points, 9, colour);
}

// A picture filling `area`, cropped by its middle (the mockup's photos).
void picture(ImDrawList* draw, WGPUTextureView view, const std::pair<int, int>& pixels, const Rect area, const float rounding,
             const ImU32 tint = IM_COL32_WHITE) {
    if (!view || pixels.first <= 0 || pixels.second <= 0) {
        draw->AddRectFilled(area.min, area.max, rgb(42, 45, 52), rounding);
        return;
    }
    const auto source = static_cast<float>(pixels.first) / static_cast<float>(pixels.second);
    const auto target = area.width() / (std::max)(area.height(), 1.0f);
    ImVec2 uv0{0.0f, 0.0f}, uv1{1.0f, 1.0f};
    if (source > target) {
        const auto share = target / source;
        uv0.x = (1.0f - share) * 0.5f;
        uv1.x = 1.0f - uv0.x;
    } else {
        const auto share = source / target;
        uv0.y = (1.0f - share) * 0.5f;
        uv1.y = 1.0f - uv0.y;
    }
    draw->AddImageRounded(reinterpret_cast<ImTextureID>(view), area.min, area.max, uv0, uv1, tint, rounding);
}

void open_link(const char* url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
#else
    (void)url;
#endif
}

void soon_badge(ImDrawList* draw, const ImVec2 at, const float scale, const float alpha) {
    const auto size = ImVec2{72.0f * scale, 28.0f * scale};
    const Rect box{at, {at.x + size.x, at.y + size.y}};
    draw->AddRectFilled(box.min, box.max, rgb(12, 13, 16, static_cast<int>(215.0f * alpha)), 14.0f * scale);
    draw->AddRect(box.min, box.max, rgb(255, 255, 255, static_cast<int>(70.0f * alpha)), 14.0f * scale);
    const auto text = std::string("Скоро");
    const auto measured = label_size(ui::small_font(), 13.0f * scale, text);
    label(draw, ui::small_font(), 13.0f * scale, {box.centre().x - measured.x * 0.5f, box.centre().y - measured.y * 0.5f},
          rgb(235, 238, 244, static_cast<int>(255.0f * alpha)), text);
}

// A card of the mockup: the picture, its number, name and line, and the round
// arrow. Returns true when clicked (not for a card that is only "soon").
[[nodiscard]] bool draw_card(ImDrawList* draw, const char* id, const Rect area, const char* number, const char* name, const char* description,
                             WGPUTextureView view, const std::pair<int, int>& pixels, const bool primary, const bool soon, const bool clickable,
                             float& hover, const float scale) {
    (void)primary;
    hover += ((ImGui::IsMouseHoveringRect(area.min, area.max) ? 1.0f : 0.0f) - hover) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 12.0f);
    ImGui::SetCursorScreenPos(area.min);
    ImGui::PushID(id);
    const bool pressed = ImGui::InvisibleButton("##card", {area.width(), area.height()}) && clickable;
    ImGui::PopID();

    const auto lift = 3.0f * scale * hover;
    const Rect box{{area.min.x, area.min.y - lift}, {area.max.x, area.max.y - lift}};
    // The card stays quiet: only the arrow lights and the card rises.
    draw->AddRectFilled(box.min, box.max, card_fill, 24.0f * scale);
    draw->AddRect(box.min, box.max, card_line, 24.0f * scale, 0, 1.0f);

    const auto pad = 25.0f * scale;
    const auto text_height = (area.height() > 400.0f * scale ? 110.0f : 105.0f) * scale;
    const Rect photo{{box.min.x + pad, box.min.y + pad}, {box.max.x - pad, box.max.y - text_height}};
    if (view) {
        picture(draw, view, pixels, photo, 13.0f * scale, rgb(255, 255, 255, 255));
        // The picture's own thin frame, as in the mockup.
        draw->AddRect(photo.min, photo.max, rgb(255, 255, 255, 32), 13.0f * scale, 0, 1.0f * scale);
    } else {
        draw->AddRectFilled(photo.min, photo.max, rgb(38, 41, 48), 13.0f * scale);
        draw->AddRect(photo.min, photo.max, rgb(255, 255, 255, 32), 13.0f * scale, 0, 1.0f * scale);
    }

    // The mockup puts the number on the same line as the name, to its left.
    label(draw, ui::small_font(), 14.0f * scale, {box.min.x + 29.0f * scale, box.max.y - 87.0f * scale}, dim, number);
    label(draw, ui::heading_font(), 30.0f * scale, {box.min.x + 53.0f * scale, box.max.y - 94.0f * scale}, white, name);
    label(draw, ui::body_font(), 14.0f * scale, {box.min.x + 30.0f * scale, box.max.y - 50.0f * scale}, grey, description);

    const auto radius = 22.0f * scale;
    const auto centre = ImVec2{box.max.x - pad - radius, box.max.y - 57.0f * scale};
    const auto lit = hover;
    draw->AddCircleFilled(centre, radius, mix_colour(rgb(45, 48, 55), rgb(247, 248, 250), lit), 48);
    arrow_up_right(draw, centre, 13.0f * scale, mix_colour(rgb(205, 210, 219), rgb(20, 21, 24), lit), 1.6f * scale);

    if (soon) {
        soon_badge(draw, {box.max.x - pad - 72.0f * scale, box.min.y + pad + 12.0f * scale}, scale, 0.9f);
    }
    return pressed;
}

// A small outlined button of the header ("Войти").
[[nodiscard]] bool header_button(ImDrawList* draw, const char* id, const Rect area, const char* text, const float scale, float& hover) {
    hover += ((ImGui::IsMouseHoveringRect(area.min, area.max) ? 1.0f : 0.0f) - hover) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
    ImGui::SetCursorScreenPos(area.min);
    ImGui::PushID(id);
    const bool pressed = ImGui::InvisibleButton("##button", {area.width(), area.height()});
    ImGui::PopID();
    draw->AddRectFilled(area.min, area.max, rgb(255, 255, 255, static_cast<int>(8.0f + 10.0f * hover)), 10.0f * scale);
    draw->AddRect(area.min, area.max, rgb(255, 255, 255, static_cast<int>(48.0f + 45.0f * hover)), 10.0f * scale);
    const auto measured = label_size(ui::button_font(), 14.0f * scale, text);
    label(draw, ui::button_font(), 14.0f * scale,
          {area.centre().x - measured.x * 0.5f, area.centre().y - measured.y * 0.5f}, white, text);
    return pressed;
}

// Two pages of one editor as a single segmented control in the page header.
[[nodiscard]] int header_tabs(ImDrawList* draw, const char* id, const Rect area, const char* first, const char* second,
                              const int active, float* hover) {
    draw->AddRectFilled(area.min, area.max, rgb(255, 255, 255, 9), 10.0f);
    draw->AddRect(area.min, area.max, rgb(255, 255, 255, 32), 10.0f);
    const float half = area.width() * 0.5f;
    int clicked = -1;
    for (int i = 0; i < 2; ++i) {
        const Rect box{{area.min.x + half * static_cast<float>(i), area.min.y},
                       {area.min.x + half * static_cast<float>(i + 1), area.max.y}};
        hover[i] += ((ImGui::IsMouseHoveringRect(box.min, box.max) ? 1.0f : 0.0f) - hover[i]) *
                    (std::min)(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
        ImGui::SetCursorScreenPos(box.min);
        ImGui::PushID(id);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##tab", {box.width(), box.height()})) clicked = i;
        ImGui::PopID();
        ImGui::PopID();
        const bool chosen = i == active;
        const ImVec2 inside_min{box.min.x + 2.0f, box.min.y + 2.0f};
        const ImVec2 inside_max{box.max.x - 2.0f, box.max.y - 2.0f};
        if (chosen) {
            draw->AddRectFilled(inside_min, inside_max, rgb(247, 248, 250), 8.0f);
        } else if (hover[i] > 0.01f) {
            draw->AddRectFilled(inside_min, inside_max, rgb(255, 255, 255, static_cast<int>(8.0f + 12.0f * hover[i])), 8.0f);
        }
        const auto text = i == 0 ? first : second;
        const auto measured = label_size(ui::button_font(), 13.0f, text);
        label(draw, ui::button_font(), 13.0f,
              {box.centre().x - measured.x * 0.5f, box.centre().y - measured.y * 0.5f},
              chosen ? rgb(19, 21, 25) : hover[i] > 0.5f ? white : grey, text);
    }
    return clicked;
}

// The header of an inner page: back, its name and line, the same clock and
// account as the home page.
void page_heading(ImDrawList* draw, const Rect content, const char* name, const char* line, const float scale, const std::string& clock,
                  const std::string& date, const std::string& player, float& account_hover, bool& back, bool& account_clicked) {
    const auto back_box = Rect{{content.min.x, content.min.y}, {content.min.x + 42.0f * scale, content.min.y + 42.0f * scale}};
    ImGui::SetCursorScreenPos(back_box.min);
    back = ImGui::InvisibleButton("##back", {back_box.width(), back_box.height()});
    draw->AddRectFilled(back_box.min, back_box.max, rgb(255, 255, 255, ImGui::IsItemHovered() ? 20 : 8), 12.0f * scale);
    draw->AddRect(back_box.min, back_box.max, rgb(255, 255, 255, 40), 12.0f * scale);
    label_centered(draw, ui::button_font(), 22.0f * scale, back_box.centre(), white, "←");

    label(draw, ui::brand_font(), 27.0f * scale, {content.min.x + 60.0f * scale, content.min.y + 3.0f * scale}, white, name);
    label(draw, ui::small_font(), 13.0f * scale, {content.min.x + 60.0f * scale, content.min.y + 43.0f * scale}, grey, line);

    label_right(draw, ui::clock_font(), 27.0f * scale, content.max.x - 330.0f * scale, content.min.y + 2.0f * scale, white, clock);
    label_right(draw, ui::small_font(), 12.0f * scale, content.max.x - 330.0f * scale, content.min.y + 40.0f * scale, grey, date);
    const ImVec2 avatar_centre{content.max.x - 274.0f * scale, content.min.y + 26.0f * scale};
    draw->AddLine({content.max.x - 304.0f * scale, avatar_centre.y - 26.0f * scale},
                  {content.max.x - 304.0f * scale, avatar_centre.y + 26.0f * scale}, rgb(255, 255, 255, 40), 1.0f);
    draw->AddCircleFilled(avatar_centre, 22.0f * scale, rgb(42, 46, 55), 40);
    label_centered(draw, ui::heading_font(), 18.0f * scale, avatar_centre, white, player.empty() ? "Г" : "D");
    const auto player_name = player.empty() ? std::string("Гость") : player;
    const auto player_level = player.empty() ? std::string("Уровень 0") : std::string("Аккаунт");
    const auto name_size = label_size(ui::button_font(), 13.0f * scale, player_name);
    const auto level_size = label_size(ui::small_font(), 11.0f * scale, player_level);
    const auto name_block = name_size.y + 3.0f * scale + level_size.y;
    const auto name_top = avatar_centre.y - name_block * 0.5f;
    label(draw, ui::button_font(), 13.0f * scale, {content.max.x - 240.0f * scale, name_top}, white, player_name);
    label(draw, ui::small_font(), 11.0f * scale, {content.max.x - 240.0f * scale, name_top + name_size.y + 3.0f * scale}, dim,
          player_level);
    const auto button = Rect{{content.max.x - 132.0f * scale, avatar_centre.y - 22.0f * scale},
                             {content.max.x, avatar_centre.y + 22.0f * scale}};
    (void)back_box;
    account_clicked = header_button(draw, "##account", button, player.empty() ? "Войти" : "Выход", scale, account_hover);
}

#endif


} // namespace

struct Launcher::State {
    // The new shell's pages: the mockup's home, the solo setup (the old Single
    // player tab), settings, the account place, and a "soon" card's page.
    enum class Page { home, solo, settings, account, soon, multiplayer, editor };
    Page page = Page::home;
    bool embedded_settings = false;
    bool embedded_back = false;
    int settings_section = 0; // 0 game, 1 graphics, 2 controls
    int soon_kind = 0;        // 0 multiplayer, 1 depot, 2 editor
    std::optional<SessionRequest> pending_session;
    std::string session_note;
    float card_hover[8]{};
    float account_hover = 0.0f;
    // The site's account (account.hpp): the form's fields, the token and the
    // last known user, and the worker that talks to dark-team.ru.
    std::array<char, 128> account_email{};
    std::array<char, 128> account_password{};
    std::string account_token;
    std::string account_name;
    // The multiplayer page's event: one request at a time, refreshed while
    // the page is open (and on its Refresh button).
    std::future<mp::Result> mp_future;
    mp::Result mp_result;
    std::chrono::steady_clock::time_point mp_fetched{};
    bool mp_fetched_once = false;
    // The multiplayer page's inner tabs: the event and shared server, or the
    // public rooms of the relay (and a room of one's own beside them).
    int mp_tab = 0;
    float mp_tab_hover[2]{};
    // User-hosted rooms (mp_rooms.hpp, relay/README.md): public rooms of the
    // relay, a room prepared by this menu's lobby and the worker calls.
    std::future<mp::RoomList> rooms_future;
    mp::RoomList rooms_result;
    std::chrono::steady_clock::time_point rooms_fetched{};
    bool rooms_fetched_once = false;
    std::uint64_t rooms_generation = 0;
    std::uint64_t rooms_future_generation = 0;
    std::string rooms_error;
    std::array<char, 24> room_code{};
    int room_visibility = 0; // 0 private, 1 public
    int room_route = -1;
    int room_minutes = 12 * 60; // the room's clock, season and weather as the server starts
    int room_season = 1;
    int room_weather = 0;
    bool room_dynamic_weather = false;
    int room_players = 10; // the room's places, the host included (2..10)
    int room_pending_minutes = 12 * 60, room_pending_season = 1, room_pending_weather = 0, room_pending_players = 10;
    bool room_pending_dynamic_weather = false;
    int room_error_status = 0;
    std::string room_error;
    std::string room_status;
    std::future<mp::RoomCreated> room_create_future;
    std::future<mp::RoomJoin> room_join_future;
    std::future<mp::RoomHeartbeat> room_heartbeat_future;
    bool room_joining = false;
    bool room_creating = false;
    bool room_create_public = false;
    struct HostRoom {
        bool preparing = false; // server started, waiting for its local port
        bool ready = false;     // the server answers; the relay streams live
        bool active = false;    // the host is in its game
        bool is_public = false;
        std::string roomId, hostSecret, dataHost, relayAddress, password, nick, route, error;
        int localPort = 0;
        int nativeDataPort = 0;
        int players = 0;
        int maxPlayers = 9; // the guests' places (the relay's count); totalPlayers adds the host
        int totalPlayers = 10;
        int minutes = 12 * 60;
        int season = 1;
        int weather = 0;
        bool dynamic_weather = false;
        long long expiresAt = 0;
#ifdef _WIN32
        HANDLE server_process = nullptr;
#endif
        std::chrono::steady_clock::time_point next_heartbeat{};
        std::chrono::steady_clock::time_point next_port_check{};
    } host_room;
    std::string account_email_text;
    std::string account_role;
    std::string account_position;
    std::string account_error;
    bool account_busy = false;
    bool account_banned = false;
    std::string account_ban_reason;
    std::future<AccountResult> account_task;
    std::future<std::pair<bool, std::string>> ban_task;
    HardwareInfo hardware;
    float start_hover = 0.0f;
    std::unique_ptr<menu::ImageCache> images;
#ifdef OPENRTS_HAS_WGPU
    RadialBackdrop backdrop;
#endif
    std::string image_dir;
    enum class EditorPage { consist, scenario };
    EditorPage editor_page = EditorPage::consist;
    // The session was started by the scenario editor's "Проверить": when it
    // ends, the menu returns to that page instead of the home screen.
    bool editor_session = false;
    ConsistEditor editor;
    ScenarioEditor scenario;
    float editor_switch_hover = 0.0f;
    float editor_switch_hover2 = 0.0f;

    fs::path exe_dir;
    fs::path root;
    std::array<char, 1024> root_text{};
    std::shared_ptr<core::Vfs> vfs;
    std::vector<std::string> routes;      // the folders (remembered, given to the game)
    std::vector<std::string> route_names; // shown: the .trk's Name, else the folder
    // The chosen route's own ones first (a route built from a project
    // carries them: assets::route_consists), then the game's.
    std::vector<std::string> consists;
    std::vector<std::string> consist_search; // viewer::search_form(consists[i])
    // Wagon-only consists are not shown: RTS's consist list is a list of
    // trains to drive, and a train without an engine or a motor car cannot
    // be one. Unreadable files stay visible rather than disappear silently.
    int consists_without_engine = 0;
    std::size_t own_consists = 0;            // so many of them are the route's
    std::vector<std::string> game_consists;  // by name, with their search_form
    std::vector<std::string> game_consist_search;
    std::vector<formats::TrainPath> paths;
    int route = -1, consist = -1, path = -1; // -1 path: the route's first
    std::array<char, 128> filter{};
    int minutes = 12 * 60;
    int season = 1, weather = 0, start = 0; // start: running, on, cold
    int spawn = 0;                          // spawn_names
    std::vector<std::string> situations;    // saved for the chosen route (the game's Train window)
    int situation = -1;                     // -1: none
    // Saved games of the chosen route (the game's panel, F2), the newest
    // first: one chosen starts the game from it, as RTS's Load did.
    std::vector<std::string> saves;
    int save = -1;                          // -1: a new game
    // The chosen route's RTS scenarios (RTS_ACT/*.act); one chosen sets the
    // trains, the time, season and weather and the start (-1: none).
    std::vector<formats::ActivityFile> activities;
    int activity = -1;
    bool sound = true;
    // The train on chocks at both ends when its consist has none (--chocks).
    bool chocks = false;
    bool vr = false; // the game in a headset (--vr, docs/vr.md)
    int vr_scale = 150; // its resolution, % of the headset's recommended (--vr-scale)
    float volume = 0.5f;
    bool vsync = true;
    // The brakes, the game's Train window's too (brake_settings_ui.hpp).
    viewer::BrakeSettings brakes;
    // The graphics settings, the game's panel's too (graphics_settings.hpp):
    // each change written at once, only what changed.
    viewer::GraphicsSettings graphics;
    viewer::OwnPresetsUi own_presets; // the presets of one's own, to share
    std::optional<float> fov; // "fov", else RTS's config.ini
    int fps_limit = 0; // the game's FPS limit, shared with its panel ("fps_limit"): 0 none, 30..500
    viewer::WindowMode window_mode = viewer::WindowMode::fullscreen; // the game's window ("window_mode"), shared with its panel
    std::string status;
    bool registry_missing = false; // "From the registry" found nothing
    // MVer = 1 in RTS's registry key (core/installation.hpp), read once;
    // "Set MVer" pressed and still not 1.
    std::optional<std::optional<bool>> mver;
    bool mver_failed = false;
    Tab tab = Tab::single;
    bool select_tab = true; // the tab bar is told to show `tab` on the next frame
    // Network play: the server ("host[:port]", port 800 when none is given),
    // the nick, the servers joined before (newest first).
    std::array<char, 256> address{};
    std::array<char, 64> nick{};
    std::vector<std::string> servers;
    int net_role = 0;  // net_role_names
    // An own server: only its settings' place, the server is not there yet
    // (docs/roadmap.md, stage 3).
    int host_port = 800;
    int host_players = 0; // 0: RTS and openRTS (Legacy), 1: openRTS only
    // The running game; for a network game, how far it got in joining.
    bool network_game = false;
    bool cancelled = false;
    NetStep net_step = NetStep::none;
    std::string net_reason;             // the failed status's word
    std::string net_detail;             // the route while waiting; the failure's detail
    std::string net_address, net_nick;  // what the game was started with
    std::string net_error;              // why the last join failed, on the multiplayer page
    std::uint64_t log_read = 0;         // bytes of openrts.log read
    std::string log_line;               // its unfinished last line
    std::chrono::steady_clock::time_point next_log_check{};
    // The route's situations are read again now and then: one saved in the
    // game (its Train window) shows up without choosing the route again.
    std::chrono::steady_clock::time_point next_situation_scan{};
#ifdef _WIN32
    HANDLE process = nullptr;
#endif

    // "What's new" (update::parse_changelog): the CHANGELOG.md beside the
    // program (a build of the sources: the sources'). Shown once for a
    // version (remembered as "whats_new_seen"): after an update, what changed
    // since the version before it; never at a player's first start (no RTS
    // folder chosen yet). The Information tab shows every version, folded.
    std::vector<update::VersionChanges> whats_new;
    bool whats_new_all = false;      // every version, folded (the Information tab's)
    bool whats_new_popup = false;    // opens on the next frame
    bool whats_new_at_start = true;  // off for --capture
    bool whats_new_checked = false;
    std::optional<std::string> updated_from; // --updated <version>
    std::string whats_new_error;     // no CHANGELOG.md found
    [[nodiscard]] std::string changelog_text() const {
        std::error_code error;
        auto folder = exe_dir;
        for (int up = 0; up < 5 && !folder.empty(); ++up, folder = folder.parent_path()) {
            const auto file = folder / "CHANGELOG.md";
            if (!fs::is_regular_file(file, error)) continue;
            std::ifstream in(file, std::ios::binary);
            return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        }
        return {};
    }
    void check_whats_new();
    void open_whats_new_all();
    void draw_whats_new_popup();

    // openrts-ace (tools/ace): beside the game in a release's tools\, in a
    // build's tools\ace\Release\; empty when neither is there.
    std::string ace_status;
    [[nodiscard]] fs::path ace_tool() const {
        std::error_code error;
        for (const auto& candidate : {exe_dir / "tools" / "openrts-ace.exe",
                                      exe_dir.parent_path().parent_path() / "tools" / "ace" / "Release" / "openrts-ace.exe"}) {
            if (fs::exists(candidate, error)) return candidate;
        }
        return {};
    }
    // Runs it with `arguments`, no window, waiting up to 10 s: its exit code
    // (-1: did not start or finish).
    [[nodiscard]] int run_ace_tool(const std::string& arguments) const {
#ifdef _WIN32
        const auto tool = ace_tool();
        if (tool.empty()) return -1;
        std::wstring line = L"\"" + tool.wstring() + L"\" " + from_utf8(arguments).wstring();
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION info{};
        if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info)) return -1;
        DWORD code = static_cast<DWORD>(-1);
        if (WaitForSingleObject(info.hProcess, 10000) == WAIT_OBJECT_0) GetExitCodeProcess(info.hProcess, &code);
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
        return static_cast<int>(code);
#else
        (void)arguments;
        return -1;
#endif
    }
    void draw_ace_settings();

    [[nodiscard]] bool running() const {
#ifdef _WIN32
        return process != nullptr;
#else
        return false;
#endif
    }

    // A network game still joining: it can be cancelled.
    [[nodiscard]] bool joining() const noexcept {
        return network_game && (net_step == NetStep::connecting || net_step == NetStep::waiting || net_step == NetStep::loading);
    }

    void set_root(const fs::path& folder) {
        root = folder;
        set_text(root_text, utf8(root));
    }

    void load_settings() {
        viewer::apply_settings_defaults();
        fs::path folder;
        if (const auto value = remembered("root"); value && is_installation(from_utf8(*value))) folder = from_utf8(*value);
        if (folder.empty()) {
            // The openRTS folder sits in the RTS installation; or a build folder below it.
            std::error_code error;
            std::vector<fs::path> starts{fs::current_path(error), exe_dir};
            for (auto from : starts) {
                for (int up = 0; up < 6 && !from.empty() && folder.empty(); ++up) {
                    if (is_installation(from)) folder = from;
                    from = from.parent_path();
                }
            }
        }
        // Else the one Windows knows of (RTS's own key, MDD Launcher's too).
        if (folder.empty()) {
            if (const auto registered = core::registered_installation()) folder = *registered;
        }
        set_root(folder);
        minutes = std::clamp(remembered_int("launcher_time", 12 * 60), 0, 24 * 60 - 1);
        season = std::clamp(remembered_int("launcher_season", 1), 0, 3);
        weather = std::clamp(remembered_int("launcher_weather", 0), 0, 3);
        start = std::clamp(remembered_int("launcher_start", 0), 0, 2);
        sound = remembered_int("launcher_sound", 1) != 0;
        chocks = remembered_int("launcher_chocks", 0) != 0;
        vr = remembered_int("launcher_vr", 0) != 0;
        vr_scale = std::clamp(remembered_int("launcher_vr_scale", 150), 50, 250);
        volume = std::clamp(remembered_float("volume", 0.5f), 0.0f, 1.0f);
        viewer::set_mouse_sensitivity(remembered_float("mouse_sensitivity", 1.0f));
        viewer::set_head_motion(remembered_float("head_motion", viewer::default_head_motion));
        viewer::set_background_sound(viewer::parse_background_sound(remembered("background_sound").value_or("").c_str()));
        viewer::set_rail_joint_layout(viewer::parse_rail_joint_layout(remembered("rail_joints").value_or("openrts").c_str()));
        viewer::set_body_motion_model(viewer::parse_body_motion_model(remembered("body_motion").value_or("openrts").c_str()));
        vsync = remembered_int("launcher_vsync", 1) != 0;
        brakes = viewer::load_brake_settings();
        load_graphics();
        spawn = std::clamp(remembered_int("launcher_spawn", 0), 0, no_train);
        fps_limit = viewer::clamp_fps_limit(remembered_int("fps_limit", 0));
        window_mode = viewer::parse_window_mode(remembered("window_mode").value_or("")).value_or(viewer::WindowMode::fullscreen);
        if (const auto value = remembered("launcher_tab")) {
            for (int i = 0; i < tab_count; ++i)
                if (*value == tab_keys[i]) tab = static_cast<Tab>(i);
            if (*value == "controls") tab = Tab::info;
        }
        set_text(address, remembered("mp_address").value_or("mp.dark-team.ru"));
        set_text(nick, remembered("mp_nick").value_or(""));
        servers = split_list(remembered("mp_servers").value_or(""));
        if (const auto value = remembered("mp_role"); value && console_role_shown) {
            for (int i = 0; i < 2; ++i)
                if (*value == net_role_keys[i]) net_role = i;
        }
    }

    // The graphics settings as kept (at the start, and after the game, whose
    // panel may have changed them).
    void load_graphics() {
        graphics = viewer::load_graphics_settings();
        fov.reset();
        if (const auto value = remembered("fov")) {
            char* end = nullptr;
            const float read = std::strtof(value->c_str(), &end);
            if (end != value->c_str()) fov = std::clamp(read, 15.0f, 100.0f);
        }
    }

    // The field of view the game takes: the remembered one, else RTS's
    // (its config.ini read once a folder), else the game's own.
    fs::path fov_root;
    float rts_fov = 48.7f;
    [[nodiscard]] float game_fov() {
        if (fov) return *fov;
        if (fov_root != root) {
            fov_root = root;
            rts_fov = 48.7f;
            if (!root.empty())
                if (const auto rts = viewer::rts_config_value(viewer::read_rts_config(root), "fov")) rts_fov = std::clamp(*rts, 15.0f, 100.0f);
        }
        return rts_fov;
    }

    void save_settings() const {
        remember("root", utf8(root));
        if (route >= 0) remember("launcher_route", routes[static_cast<std::size_t>(route)]);
        if (consist >= 0) remember("launcher_consist", consists[static_cast<std::size_t>(consist)]);
        remember("launcher_path", path >= 0 ? paths[static_cast<std::size_t>(path)].file : std::string());
        remember("launcher_time", std::to_string(minutes));
        remember("launcher_season", std::to_string(season));
        remember("launcher_weather", std::to_string(weather));
        remember("launcher_start", std::to_string(start));
        remember("launcher_sound", sound ? "1" : "0");
        remember("launcher_chocks", chocks ? "1" : "0");
        remember("launcher_vr", vr ? "1" : "0");
        remember("launcher_vr_scale", std::to_string(vr_scale));
        remember("volume", std::to_string(volume));
        remember("launcher_vsync", vsync ? "1" : "0");
        remember("launcher_spawn", std::to_string(spawn));
        remember("launcher_situation", situation >= 0 ? situations[static_cast<std::size_t>(situation)] : std::string());
        remember("launcher_tab", tab_keys[static_cast<int>(tab)]);
        remember("mp_address", address_text());
        remember("mp_nick", nick_text());
        remember("mp_servers", join_list(servers));
        remember("mp_role", net_role_keys[net_role]);
    }

    // ROUTES as the VFS shows it: the folders with a .trk.
    void list_routes() {
        routes.clear();
        route_names.clear();
        consists.clear();
        consists_without_engine = 0;
        paths.clear();
        route = consist = path = -1;
        vfs.reset();
        status.clear();
        if (!is_installation(root)) {
            editor.set_content(nullptr, {});
            status = tr("There is no ROUTES folder here: give the build folder.");
            return;
        }
        vfs = std::make_shared<core::Vfs>();
        core::mount_installation(*vfs, root, core::load_installation_config(root));
        vfs->build_index();
        editor.set_content(vfs, root);
        if (const auto folder = core::VirtualPath::parse("ROUTES")) {
            for (const auto& entry : vfs->list(*folder)) { // sorted by name
                if (!entry.directory) continue;
                bool track = false;
                for (const auto& file : vfs->list(entry.path))
                    if (!file.directory && lower(std::string(file.path.filename())).ends_with(".trk")) track = true;
                if (!track) continue;
                routes.emplace_back(entry.path.filename());
                // The route's Name as RTS's menu shows it (a converted ZDS
                // route's "Kyiv-Poltava (ZDS)"), else its folder.
                std::string shown;
                try {
                    shown = formats::load_route_definition(*vfs, entry.path).name;
                } catch (const std::exception&) {
                }
                if (shown.empty()) shown = routes.back();
                // A route built from an openRTS project (docs/editor.md, 2.4).
                if (assets::read_route_manifest(*vfs, entry.path)) shown += tr(" (openRTS)");
                route_names.push_back(shown);
            }
        }
        core::tell_routes_apart(route_names, routes);
    }

    // A project built while the game or the editor ran: its route is in the
    // list at once (docs/editor.md, 2.3), the chosen route kept.
    // A route built again: its own consists too.
    void add_built_routes() {
        if (!vfs) return;
        const bool rebuilt = core::reread_built_routes(*vfs, root);
        if (core::mount_new_built_routes(*vfs, root) == 0 && !rebuilt) return;
        const auto chosen = route >= 0 && static_cast<std::size_t>(route) < routes.size() ? routes[static_cast<std::size_t>(route)] : std::string{};
        list_routes();
        route = -1;
        for (std::size_t i = 0; i < routes.size(); ++i)
            if (!chosen.empty() && core::fold_case(routes[i]) == core::fold_case(chosen)) route = static_cast<int>(i);
        list_consists();
    }

    // The consists to choose from on the chosen route: its own, which win
    // over the game's of the same name as in the game itself, then the rest.
    // The chosen one stays chosen while it is there.
    void list_consists() {
        const auto chosen = consist >= 0 && static_cast<std::size_t>(consist) < consists.size() ? consists[static_cast<std::size_t>(consist)] : std::string{};
        consists.clear();
        consist_search.clear();
        std::set<std::string> seen;
        if (const auto folder = vfs && route >= 0 ? core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(route)]) : std::nullopt) {
            for (const auto& path : assets::route_consists(*vfs, *folder)) {
                const auto name = con_name(std::string(path.filename()));
                if (!seen.insert(core::fold_case(name)).second) continue;
                consists.push_back(name);
                consist_search.push_back(viewer::search_form(name));
            }
        }
        own_consists = consists.size();
        for (std::size_t i = 0; i < game_consists.size(); ++i) {
            if (!seen.empty() && seen.contains(core::fold_case(game_consists[i]))) continue;
            consists.push_back(game_consists[i]);
            consist_search.push_back(game_consist_search[i]);
        }
        consist = -1;
        choose_consist(chosen);
    }
    void choose_consist(const std::string& name) {
        for (std::size_t i = 0; i < consists.size() && !name.empty(); ++i)
            if (core::fold_case(consists[i]) == core::fold_case(name)) {
                consist = static_cast<int>(i);
                return;
            }
    }
    // A consist's name without the .con the game's own list remembers it with.
    [[nodiscard]] static std::string con_name(std::string name) {
        if (lower(name).ends_with(".con")) name.resize(name.size() - 4);
        return name;
    }

    void scan() {
        routes.clear();
        route_names.clear();
        consists.clear();
        consist_search.clear();
        own_consists = 0;
        game_consists.clear();
        game_consist_search.clear();
        paths.clear();
        route = consist = path = -1;
        vfs.reset();
        status.clear();
        if (!is_installation(root)) {
            status = tr("There is no ROUTES folder here: give the RTS folder.");
            return;
        }
        vfs = std::make_shared<core::Vfs>();
        core::mount_installation(*vfs, root, core::load_installation_config(root));
        vfs->build_index();
        list_routes();
        std::set<std::string> seen;
        std::vector<core::VirtualPath> stack;
        for (const auto* name : {"TRAINS/CONSISTS_RTS", "TRAINS/CONSISTS"})
            if (const auto folder = core::VirtualPath::parse(name)) stack.push_back(*folder);
        while (!stack.empty()) {
            const auto folder = stack.back();
            stack.pop_back();
            for (const auto& entry : vfs->list(folder)) {
                if (entry.directory) {
                    stack.push_back(entry.path);
                    continue;
                }
                std::string name(entry.path.filename());
                if (lower(name).ends_with(".con")) {
                    name.resize(name.size() - 4);
                    if (!seen.insert(core::fold_case(name)).second) continue;
                    const auto consist = formats::load_consist(*vfs, name);
                    // A file the parser cannot read is kept: hiding it would
                    // make the game look as if the content were absent.
                    if (!consist.ok() ||
                        std::any_of(consist.entries.begin(), consist.entries.end(),
                                    [](const formats::ConsistEntry& entry) { return entry.engine; })) {
                        game_consists.push_back(name);
                    } else {
                        ++consists_without_engine;
                    }
                }
            }
        }
        const auto by_name = [](const std::string& a, const std::string& b) { return core::fold_case(a) < core::fold_case(b); };
        std::sort(game_consists.begin(), game_consists.end(), by_name);
        for (const auto& name : game_consists) game_consist_search.push_back(viewer::search_form(name));
        const auto find = [](const std::vector<std::string>& list, const std::optional<std::string>& name) {
            if (!name) return -1;
            for (std::size_t i = 0; i < list.size(); ++i)
                if (core::fold_case(list[i]) == core::fold_case(*name)) return static_cast<int>(i);
            return -1;
        };
        route = find(routes, remembered("launcher_route"));
        load_paths();
        choose_consist(con_name(remembered("launcher_consist").value_or("")));
        if (const auto wanted = remembered("launcher_path"); wanted && !wanted->empty()) {
            for (std::size_t i = 0; i < paths.size(); ++i)
                if (lower(paths[i].file) == lower(*wanted)) path = static_cast<int>(i);
        }
        if (routes.empty()) status = tr("No routes in this folder.");
        else if (consists.empty() && consists_without_engine > 0)
            status = tr("No consist here has a locomotive or a motor car.");
    }

    [[nodiscard]] fs::path situation_folder() const {
        return route < 0 ? fs::path{} : viewer::user_data_directory() / "situations" / routes[static_cast<std::size_t>(route)];
    }

    // The chosen route's saved situations, by name.
    [[nodiscard]] std::vector<std::string> scan_situations() const {
        std::vector<std::string> found;
        if (route < 0) return found;
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(situation_folder(), error)) {
            if (entry.path().extension() == ".situation") found.push_back(utf8(entry.path().stem()));
        }
        std::sort(found.begin(), found.end());
        return found;
    }

    [[nodiscard]] fs::path saves_folder() const {
        return route < 0 ? fs::path{} : viewer::user_data_directory() / "saves" / routes[static_cast<std::size_t>(route)];
    }
    // The chosen route's saved games by name, the newest first.
    [[nodiscard]] std::vector<std::string> scan_saves() const {
        std::vector<std::pair<fs::file_time_type, std::string>> found;
        std::error_code error;
        if (route < 0) return {};
        for (const auto& entry : fs::directory_iterator(saves_folder(), error))
            if (entry.path().extension() == ".save") found.emplace_back(entry.last_write_time(error), utf8(entry.path().stem()));
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::vector<std::string> names;
        for (auto& [_, name] : found) names.push_back(std::move(name));
        return names;
    }
    void refresh_saves() {
        auto found = scan_saves();
        if (found == saves) return;
        const auto chosen = save >= 0 && save < static_cast<int>(saves.size()) ? saves[static_cast<std::size_t>(save)] : std::string();
        saves = std::move(found);
        save = -1;
        for (std::size_t i = 0; i < saves.size() && !chosen.empty(); ++i)
            if (saves[i] == chosen) save = static_cast<int>(i);
    }

    // The route's saved situations, the remembered one chosen again.
    void load_situations() {
        situations = scan_situations();
        situation = -1;
        if (const auto wanted = remembered("launcher_situation"); wanted && !wanted->empty()) {
            for (std::size_t i = 0; i < situations.size(); ++i)
                if (situations[i] == *wanted) situation = static_cast<int>(i);
        }
    }

    // The situations read again (saved or deleted meanwhile), the chosen
    // one kept while it is there.
    void refresh_situations() {
        auto found = scan_situations();
        if (found == situations) return;
        const auto chosen = situation >= 0 ? situations[static_cast<std::size_t>(situation)] : std::string();
        situations = std::move(found);
        situation = -1;
        for (std::size_t i = 0; i < situations.size() && !chosen.empty(); ++i)
            if (situations[i] == chosen) situation = static_cast<int>(i);
    }

    // A consist is wanted: not when the trains come from a scenario or a
    // situation, or there is no train.
    [[nodiscard]] bool consist_used() const noexcept { return spawn != no_train && situation < 0 && activity < 0 && save < 0; }
    [[nodiscard]] bool ready() const noexcept { return route >= 0 && (save >= 0 || !consist_used() || consist >= 0); }
    [[nodiscard]] const formats::ActivityFile* chosen_activity() const noexcept {
        return activity >= 0 && activity < static_cast<int>(activities.size()) ? &activities[static_cast<std::size_t>(activity)] : nullptr;
    }

    // The shell's request from the solo choices. A saved game or a scenario
    // sets its own clock and trains; the request then only names the files.
    [[nodiscard]] SessionRequest make_session() const {
        SessionRequest request;
        request.root = root;
        if (route >= 0) request.route = routes[static_cast<std::size_t>(route)];
        if (save >= 0 && save < static_cast<int>(saves.size())) {
            request.save = saves_folder() / (saves[static_cast<std::size_t>(save)] + ".save");
        } else if (const auto* chosen = chosen_activity()) {
            request.activity = chosen->file;
            request.minutes = std::clamp(chosen->activity.start_time / 60, 0, 24 * 60 - 1);
            request.season = std::clamp(chosen->activity.season, 0, 3);
            request.weather = std::clamp(chosen->activity.weather, 0, 3);
        } else if (situation >= 0 && situation < static_cast<int>(situations.size())) {
            request.situation = situation_folder() / (situations[static_cast<std::size_t>(situation)] + ".situation");
        } else if (consist_used() && consist >= 0) {
            request.consist = consists[static_cast<std::size_t>(consist)];
            if (path >= 0 && path < static_cast<int>(paths.size())) request.path = paths[static_cast<std::size_t>(path)].file;
        }
        request.start_state = start == 1 ? 1 : start == 2 ? 0 : -1;
        request.start_view = spawn == 0 ? 1 : spawn == 1 ? 2 : spawn == 2 ? 3 : 0;
        if (request.save.empty() && request.activity.empty()) {
            request.minutes = minutes;
            request.season = season;
            request.weather = weather;
        }
        request.realistic_air = true;
        request.brakes = brakes;
        request.sound = sound;
        request.volume = volume;
        request.title = request.route;
        if (!request.consist.empty()) request.title += " — " + request.consist;
        return request;
    }

    void open_editor() {
        editor.set_content(vfs, root);
        scenario.set_content(vfs, root);
        editor.open();
        editor_page = EditorPage::consist;
        page = Page::editor;
    }

    void begin_session() {
        if (running() || !ready()) return;
        pending_session = make_session();
        save_settings();
        status.clear();
        session_note.clear();
    }

    [[nodiscard]] SessionRequest make_network_session() const {
        SessionRequest request;
        request.root = root;
        request.network = true;
        request.address = address_text();
        request.nick = nick_text();
        request.console = net_role == net_role_dispatcher;
        // A player sits in the assigned train's cab; the console has no train.
        request.start_view = request.console ? 0 : 1;
        request.sound = sound;
        request.volume = volume;
        request.title = request.address;
        return request;
    }

    // Joining a server stays in this process, as the single player does: the
    // shell connects and builds the route snapshot on its worker.
    void begin_network_session() {
        if (pending_session || running() || !network_ready() || account_token.empty()) return;
        pending_session = make_network_session();
        network_game = true;
        cancelled = false;
        net_address = pending_session->address;
        net_nick = pending_session->nick;
        net_step = NetStep::connecting;
        net_reason.clear();
        net_detail.clear();
        net_error.clear();
        save_settings();
        status = net_message();
    }

    [[nodiscard]] std::string address_text() const { return trimmed(address.data()); }
    [[nodiscard]] std::string nick_text() const { return trimmed(nick.data()); }
    [[nodiscard]] bool nick_fits() const {
        const auto length = characters(nick_text());
        return length >= 1 && length <= nick_limit;
    }
    // A server can be joined: the RTS folder (the server's route is opened
    // from it), an address and a nick.
    [[nodiscard]] bool network_ready() const { return vfs != nullptr && !address_text().empty() && nick_fits(); }
    [[nodiscard]] bool ready_for(const Tab which) const { return which == Tab::network ? network_ready() : ready(); }

    void load_paths() {
        list_consists();
        load_situations();
        saves = scan_saves();
        save = -1;
        paths.clear();
        path = -1;
        activities.clear();
        activity = -1;
        if (!vfs || route < 0) return;
        if (const auto folder = core::VirtualPath::parse("ROUTES/" + routes[static_cast<std::size_t>(route)])) {
            activities = formats::load_activities(*vfs, *folder);
            std::erase_if(activities, [](const formats::ActivityFile& file) { return !file.activity.ok(); });
            paths = formats::load_train_paths(*vfs, *folder);
            std::erase_if(paths, [](const formats::TrainPath& p) { return !p.ok(); });
            std::sort(paths.begin(), paths.end(), [](const formats::TrainPath& a, const formats::TrainPath& b) {
                return lower(a.name.empty() ? a.file : a.name) < lower(b.name.empty() ? b.file : b.name);
            });
        }
    }

    [[nodiscard]] fs::path game_exe() const {
        const std::vector<fs::path> candidates{
            exe_dir / "openrts_viewer.exe",
            exe_dir.parent_path().parent_path() / "viewer" / exe_dir.filename() / "openrts_viewer.exe",
        };
        std::error_code error;
        for (const auto& candidate : candidates)
            if (fs::is_regular_file(candidate, error)) return candidate;
        return {};
    }

    // The map editor, or its consist editor in front.
    enum class Editor { none, map, consist };

    // The game's command line for a tab's choice (empty: not ready, or no
    // game); `opened`: the editor on the chosen route (docs/editor.md), the
    // route all it needs.
    [[nodiscard]] std::string command_line(const Tab which, const Editor opened = Editor::none) const {
        const bool editor = opened != Editor::none;
        if (editor ? route < 0 : !ready_for(which)) return {};
        const auto exe = game_exe();
        if (exe.empty()) return {};
        std::vector<std::string> args{utf8(exe), "--window"};
        if (editor) {
            args.insert(args.end(), {"--route", routes[static_cast<std::size_t>(route)], "--root", utf8(root), "--editor"});
            if (opened == Editor::consist) args.push_back("--editor-consist");
        } else if (which == Tab::network) {
            // The route, its season and weather, the time and the train are the server's.
            args.insert(args.end(), {"--mp-connect", address_text(), "--mp-nick", nick_text(), "--root", utf8(root)});
            if (net_role == net_role_dispatcher) {
                args.push_back("--mp-console");
            } else {
                args.insert(args.end(), {"--spawn", "cab"});
            }
        } else {
            args.insert(args.end(), {"--route", routes[static_cast<std::size_t>(route)], "--root", utf8(root)});
            if (save >= 0 && save < static_cast<int>(saves.size())) {
                // A saved game: its scenario, trains, clock and weather are in
                // the file (the game reads them from it).
                args.insert(args.end(), {"--load", utf8(saves_folder() / from_utf8(saves[static_cast<std::size_t>(save)] + ".save"))});
            } else if (const auto* chosen = chosen_activity()) {
                // The scenario sets the trains, the start, the time, season
                // and weather (the game reads them from it).
                args.insert(args.end(), {"--activity", chosen->file});
            } else if (situation >= 0) {
                args.insert(args.end(), {"--situation", utf8(situation_folder() / from_utf8(situations[static_cast<std::size_t>(situation)] + ".situation"))});
            } else if (consist_used()) {
                args.insert(args.end(), {"--consist", consists[static_cast<std::size_t>(consist)]});
                if (path >= 0) {
                    args.push_back("--path");
                    args.push_back(paths[static_cast<std::size_t>(path)].file);
                }
            }
            if (!chosen_activity() && save < 0) {
                if (spawn != no_train) args.insert(args.end(), {"--spawn", spawn_keys[spawn]});
                char time[16];
                std::snprintf(time, sizeof time, "%02d:%02d", minutes / 60, minutes % 60);
                args.insert(args.end(), {"--time", time, "--season", season_keys[season], "--weather", weather_keys[weather]});
                if (start == 1) args.insert(args.end(), {"--start", "on"});
                if (start == 2) args.insert(args.end(), {"--start", "cold"});
                if (chocks) args.push_back("--chocks");
            }
        }
        if (sound) {
            args.insert(args.end(), {"--volume", std::to_string(volume)});
        } else {
            args.push_back("--no-sound");
        }
        if (graphics.msaa != 4) args.insert(args.end(), {"--msaa", std::to_string(graphics.msaa)});
        if (!vsync) args.push_back("--no-vsync");
        if (graphics.experimental) args.push_back("--experimental");
        if (graphics.hdr) args.push_back("--hdr");
        // HDR output and VR: not in the editor (its panels are drawn in SDR).
        if (graphics.hdr && graphics.hdr_output && !editor)
            args.insert(args.end(), {"--hdr-output", "--hdr-paper-white", std::to_string(graphics.hdr_paper_white), "--hdr-peak",
                                     std::to_string(graphics.hdr_peak)});
#ifdef OPENRTS_HAS_XR
        if (vr && !editor) args.insert(args.end(), {"--vr", "--vr-scale", std::to_string(vr_scale / 100.0f)});
#endif
        std::string command;
        for (const auto& a : args) command += (command.empty() ? "" : " ") + quoted(a);
        return command;
    }

    // What the running network game is doing, or why it could not join.
    [[nodiscard]] std::string net_message() const {
        switch (net_step) {
        case NetStep::none: return {};
        case NetStep::connecting: return trf("Connecting to %s...", net_address.c_str());
        case NetStep::waiting:
            return trf("On the server, route %s. Waiting for a train: the dispatcher assigns one to %s on the console.", net_detail.c_str(),
                       net_nick.c_str());
        case NetStep::loading: return tr("A train is assigned: loading the world and the route...");
        case NetStep::playing: return trf("In the game on %s. The menu comes back when it is closed.", net_address.c_str());
        case NetStep::failed: break;
        }
        if (net_reason == "unreachable") return trf("The server %s does not answer: check the address and the port.", net_address.c_str());
        if (net_reason == "no-answer") return tr("The server does not answer, try again.");
        if (net_reason == "refused") {
            if (net_detail == "nick") return trf("The nick %s is in use on the server: choose another.", net_nick.c_str());
            if (net_detail == "full") return tr("The server takes no new players.");
            if (net_detail == "version") return tr("The server speaks another protocol version (RTS's is 101).");
            if (net_detail.starts_with("old "))
                return trf("The server takes openRTS %s or newer, this one is %s: update the game.", net_detail.substr(4).c_str(),
                           std::string(core::version()).c_str());
            if (net_detail == "revision") return tr("The server speaks another revision of openRTS's protocol: the game or the server needs an update.");
            if (net_detail == "rts-on-v2") return tr("The server takes openRTS's protocol 2 alone, not RTS's login.");
            if (net_detail == "console") return tr("The server lets in the dispatcher from another computer only with its dispatcher password, and it has none set.");
            if (net_detail == "password") return tr("The dispatcher password is wrong.");
            return trf("The server refused the login (code %s).", net_detail.c_str());
        }
        if (net_reason == "closed") {
            if (net_detail == "taken-over")
                return tr("Someone logged in under your nick again (another game window or another computer): the server keeps the latest login.");
            if (net_detail == "kicked") return tr("The dispatcher disconnected you from the server.");
            if (net_detail == "stops") return tr("The server was stopped.");
            if (net_detail == "timed-out") return tr("The server heard nothing from the game for too long and closed the connection.");
            if (net_detail == "flooding") return tr("The server disconnected the game: it sent too much at once.");
            return tr("The server closed the connection.");
        }
        if (net_reason == "no-world") return tr("The server did not send the world.");
        if (net_reason == "timeout") return tr("No train was assigned in 30 minutes.");
        if (net_reason == "no-route") return trf("The server plays route %s, and it is not in the RTS folder.", net_detail.c_str());
        return trf("The game could not join the server: see openrts.log in %s.", utf8(viewer::user_data_directory()).c_str());
    }

    // A "status: <word> [detail]" line of the game (viewer/src/main.cpp).
    void take_status(const std::string& line) {
        constexpr std::string_view prefix = "status: ";
        if (!line.starts_with(prefix)) return;
        const auto rest = line.substr(prefix.size());
        const auto space = rest.find(' ');
        const auto word = rest.substr(0, space);
        const auto detail = space == std::string::npos ? std::string() : rest.substr(space + 1);
        if (word == "connecting") {
            net_step = NetStep::connecting;
        } else if (word == "waiting") {
            net_step = NetStep::waiting;
            net_detail = detail;
        } else if (word == "loading") {
            net_step = NetStep::loading;
        } else if (word == "playing") {
            net_step = NetStep::playing;
        } else {
            net_step = NetStep::failed;
            net_reason = word;
            net_detail = detail;
        }
        status = net_message();
    }

    // The game's new lines in openrts.log, for its status lines.
    void read_log() {
#ifdef _WIN32
        const auto log_path = viewer::user_data_directory() / L"openrts.log";
        const HANDLE file = CreateFileW(log_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER at{};
        at.QuadPart = static_cast<LONGLONG>(log_read);
        if (SetFilePointerEx(file, at, nullptr, FILE_BEGIN)) {
            char buffer[16384];
            DWORD got = 0;
            while (ReadFile(file, buffer, sizeof buffer, &got, nullptr) && got > 0) {
                log_read += got;
                log_line.append(buffer, got);
                for (auto end = log_line.find('\n'); end != std::string::npos; end = log_line.find('\n')) {
                    auto line = log_line.substr(0, end);
                    log_line.erase(0, end + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    take_status(line);
                }
            }
        }
        CloseHandle(file);
#endif
    }

    void launch(const Tab which, const Editor opened = Editor::none) {
        const bool editor = opened != Editor::none;
        if (running() || (editor ? route < 0 : !ready_for(which))) return;
        if (which == Tab::network && !editor && account_token.empty()) {
            status = tr("Войдите в аккаунт dark-team.ru: мультиплеер без него недоступен.");
            page = Page::account;
            return;
        }
        const auto command = command_line(which, opened);
        if (command.empty()) {
            status = tr("openrts_viewer.exe is not found next to the menu.");
            return;
        }
        network_game = which == Tab::network && !editor;
        cancelled = false;
        net_step = network_game ? NetStep::connecting : NetStep::none;
        net_reason.clear();
        net_detail.clear();
        net_address = address_text();
        net_nick = nick_text();
        log_read = 0;
        log_line.clear();
        if (network_game) {
            std::erase(servers, net_address);
            servers.insert(servers.begin(), net_address);
            if (servers.size() > servers_kept) servers.resize(servers_kept);
        }
        save_settings();
#ifdef _WIN32
        const int length = MultiByteToWideChar(CP_UTF8, 0, command.c_str(), -1, nullptr, 0);
        std::wstring wide(static_cast<std::size_t>((std::max)(length, 1)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, command.c_str(), -1, wide.data(), length);
        // The game's console output goes to openrts.log beside the settings
        // (no console window); a network game's steps are read back from it.
        SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        const auto log_path = viewer::user_data_directory() / L"openrts.log";
        // The last two runs' logs kept beside it (openrts.1.log, then
        // openrts.2.log): a player who starts the game again has not lost
        // what happened (testers 2026-11-21: a helper's log, needed for a
        // network bug, was gone once he logged in again).
        {
            const auto older = viewer::user_data_directory() / L"openrts.2.log";
            const auto old = viewer::user_data_directory() / L"openrts.1.log";
            MoveFileExW(old.c_str(), older.c_str(), MOVEFILE_REPLACE_EXISTING);
            MoveFileExW(log_path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        const HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        if (log != INVALID_HANDLE_VALUE) {
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = log;
            startup.hStdError = log;
            startup.hStdInput = nullptr;
        }
        PROCESS_INFORMATION info{};
        const BOOL ok = CreateProcessW(nullptr, wide.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                       &startup, &info);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        if (!ok) {
            net_step = NetStep::none;
            status = viewer::trf("The game did not start (error %lu).", static_cast<unsigned long>(GetLastError()));
            return;
        }
        CloseHandle(info.hThread);
        process = info.hProcess;
        status = network_game ? net_message() : std::string(tr("The game is running. The menu comes back when it is closed."));
#else
        status = tr("Starting the game is only done on Windows yet.");
#endif
    }

    // Stops a network game that is still joining (the server sees the
    // connection close).
    void cancel() {
#ifdef _WIN32
        if (!process || !joining()) return;
        TerminateProcess(process, 1);
        cancelled = true;
#endif
    }

    void start_account_login() {
        if (account_busy) return;
        const std::string email = account_email.data();
        const std::string password = account_password.data();
        if (email.empty() || password.empty()) {
            account_error = "Введите email и пароль.";
            return;
        }
        account_error.clear();
        account_busy = true;
        HardwareInfo info = hardware;
        account_task = std::async(std::launch::async, [email, password, info] {
            auto result = account_login(email, password, info.hwid);
            if (result.ok) account_report_hwid(result.token, info);
            return result;
        });
    }

    void start_account_validate() {
        if (account_busy || account_token.empty()) return;
        account_busy = true;
        const std::string token = account_token;
        account_task = std::async(std::launch::async, [token] { return account_validate(token); });
    }

    void start_ban_check() {
        if (hardware.hwid.empty()) return;
        const std::string hwid = hardware.hwid;
        ban_task = std::async(std::launch::async, [hwid] {
            std::string reason;
            const bool banned = account_hwid_banned(hwid, reason);
            return std::make_pair(banned, reason);
        });
    }

    void poll_account() {
        if (ban_task.valid() && ban_task.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
            auto [banned, reason] = ban_task.get();
            account_banned = banned;
            account_ban_reason = std::move(reason);
        }
        if (!account_task.valid()) return;
        if (account_task.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) return;
        auto result = account_task.get();
        account_busy = false;
        if (result.ok) {
            account_token = result.token;
            std::fill(account_password.begin(), account_password.end(), '\0');
            if (!result.user.username.empty()) account_name = result.user.username;
            if (!result.user.email.empty()) account_email_text = result.user.email;
            if (!result.user.role.empty()) account_role = result.user.role;
            if (!result.user.position.empty()) account_position = result.user.position;
            account_error.clear();
            save_account(account_token, AccountUser{account_name, account_email_text, account_role, account_position});
        } else {
            account_error = result.error;
            // The login kept on this computer stays until the player logs out:
            // a network failure or an expired token must not sign out on the
            // next start. The explicit "log out" button clears it.
        }
    }

    void account_logout_clicked() {
        if (account_busy) return;
        if (!host_room.roomId.empty()) close_host_room(true);
        const std::string token = account_token;
        account_token.clear();
        account_name.clear();
        account_email_text.clear();
        account_role.clear();
        account_position.clear();
        account_error.clear();
        clear_account();
        if (!token.empty()) std::thread([token] { account_logout(token); }).detach();
    }

    // The player's nick from the account: RTS takes 15 characters, the site
    // and the server know the player by it.
    [[nodiscard]] std::string account_nick() const {
        std::string name = account_name;
        std::size_t chars = 0, at = 0;
        while (at < name.size() && chars < 15) {
            const unsigned char c = static_cast<unsigned char>(name[at]);
            at += c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : 4;
            ++chars;
        }
        name.resize((std::min)(at, name.size()));
        return name;
    }

    // openrts-server.exe: embedded in the game, else beside the game in a
    // release or in build/server in a build folder.
    [[nodiscard]] fs::path server_exe() const {
#ifdef _WIN32
        if (const auto embedded = extract_embedded_server(exe_dir); !embedded.empty()) return embedded;
#endif
        std::error_code error;
        for (const auto& candidate : {exe_dir / "openrts-server.exe",
                                      exe_dir.parent_path() / "server" / "openrts-server.exe",
                                      exe_dir.parent_path().parent_path() / "server" / exe_dir.filename() / "openrts-server.exe"}) {
            if (fs::is_regular_file(candidate, error)) return candidate;
        }
        return {};
    }

    void stop_host_server() {
#ifdef _WIN32
        if (!host_room.server_process) return;
        TerminateProcess(host_room.server_process, 0);
        WaitForSingleObject(host_room.server_process, 3000);
        CloseHandle(host_room.server_process);
        host_room.server_process = nullptr;
#endif
    }

    // Closes the prepared room: kills its local server at once and asks the
    // relay to remove the room (without waiting for the answer).
    void close_host_room(const bool tell_relay, const bool wait = false) {
        const std::string closed_room = host_room.roomId;
        if (tell_relay && !account_token.empty() && !closed_room.empty()) {
            const std::string token = account_token;
            if (wait) {
                (void)mp::close_room(token, closed_room);
            } else {
                std::thread([token, closed_room] { (void)mp::close_room(token, closed_room); }).detach();
            }
        }
        if (!closed_room.empty()) {
            ++rooms_generation;
            rooms_fetched_once = false;
            std::erase_if(rooms_result.rooms, [&](const mp::RoomSummary& room) { return room.id == closed_room; });
        }
        stop_host_server();
        host_room = HostRoom{};
    }

    [[nodiscard]] bool host_room_busy() const noexcept {
        return host_room.preparing || host_room.ready || host_room.active || room_creating;
    }

    void start_host_room() {
        if (host_room_busy() || room_joining || pending_session || running()) return;
        if (account_token.empty()) {
            room_error = "Войдите в аккаунт dark-team.ru.";
            return;
        }
        if (room_route < 0 || room_route >= static_cast<int>(routes.size())) {
            room_error = "Выберите маршрут комнаты.";
            return;
        }
        if (server_exe().empty()) {
            room_error = "openrts-server.exe не найден рядом с игрой.";
            return;
        }
        room_error.clear();
        room_error_status = 0;
        room_status = "Создаю комнату...";
        room_creating = true;
        room_create_public = room_visibility == 1;
        room_pending_minutes = std::clamp(room_minutes, 0, 24 * 60 - 1);
        room_pending_season = std::clamp(room_season, 0, 3);
        room_pending_weather = std::clamp(room_weather, 0, 3);
        room_pending_dynamic_weather = room_dynamic_weather;
        room_pending_players = std::clamp(room_players, 2, 10);
        const std::string token = account_token;
        const std::string visibility = room_create_public ? "public" : "private";
        const std::string route = routes[static_cast<std::size_t>(room_route)];
        const std::string title = (account_nick().empty() ? std::string("Комната") : account_nick()) + ": " + route;
        const int guests = room_pending_players - 1;
        room_create_future = std::async(std::launch::async, [token, visibility, title, route, guests] {
            // The relay counts the guests; the host makes one more place.
            return mp::create_room(token, visibility, title, route, guests);
        });
    }

    void spawn_host_server() {
#ifdef _WIN32
        const auto server = server_exe();
        const auto port = free_local_port();
        if (server.empty() || port == 0) {
            const std::string error = server.empty() ? "openrts-server.exe не найден рядом с игрой." : "Не удалось выбрать локальный порт.";
            close_host_room(true);
            room_error = error;
            return;
        }
        host_room.localPort = port;
        host_room.password = random_host_token();
        host_room.nick = account_nick();
        host_room.relayAddress = mp::relay_data_address(host_room.dataHost, host_room.nativeDataPort, 0);
        char room_time[16];
        std::snprintf(room_time, sizeof room_time, "%02d:%02d", host_room.minutes / 60, host_room.minutes % 60);
        const int guests = std::clamp(host_room.totalPlayers - 1, 1, 9);
        std::vector<std::string> args{utf8(server),
                                      "--root",
                                      utf8(root),
                                      "--route",
                                      host_room.route,
                                      "--port",
                                      std::to_string(port),
                                      "--local",
                                      "--no-consoles",
                                      "--no-window",
                                      "--client-runs-trains",
                                      "--autosave",
                                      "0",
                                      "--host-nick",
                                      host_room.nick,
                                      "--host-token",
                                      host_room.password,
                                      "--max-players",
                                      std::to_string(host_room.totalPlayers),
                                      "--time",
                                      room_time,
                                      "--season",
                                      season_keys[std::clamp(host_room.season, 0, 3)],
                                      "--weather",
                                      weather_keys[std::clamp(host_room.weather, 0, 3)],
                                      "--relay",
                                      host_room.relayAddress,
                                      host_room.roomId,
                                      host_room.hostSecret,
                                      std::to_string(guests)};
        if (host_room.dynamic_weather) args.push_back("--weather-dynamic");
        std::string command;
        for (const auto& arg : args) command += (command.empty() ? "" : " ") + quoted(arg);
        auto wide = wide_text(command);
        const auto log_path = viewer::user_data_directory() / L"mp_host_server.log";
        SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        if (log != INVALID_HANDLE_VALUE) {
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = log;
            startup.hStdError = log;
            startup.hStdInput = nullptr;
        }
        PROCESS_INFORMATION info{};
        const BOOL ok = CreateProcessW(nullptr, wide.data(), nullptr, nullptr, log != INVALID_HANDLE_VALUE, CREATE_NO_WINDOW, nullptr,
                                       nullptr, &startup, &info);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        if (!ok) {
            const std::string error = trf("Сервер комнаты не запустился (ошибка %lu).", static_cast<unsigned long>(GetLastError()));
            close_host_room(true);
            room_error = error;
            return;
        }
        CloseHandle(info.hThread);
        host_room.server_process = info.hProcess;
        host_room.preparing = true;
        host_room.next_port_check = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
#else
        close_host_room(true);
        room_error = "Комнаты доступны только в Windows.";
#endif
    }

    void start_join_room(std::string code) {
        if (host_room_busy() || room_joining || pending_session || running()) return;
        if (account_token.empty()) {
            room_error = "Войдите в аккаунт dark-team.ru.";
            return;
        }
        std::string normalized;
        for (const char c : code) {
            if (std::isspace(static_cast<unsigned char>(c))) continue;
            normalized.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
        if (normalized.size() != 8) {
            room_error = "Код комнаты — 8 знаков.";
            return;
        }
        room_error.clear();
        room_error_status = 0;
        room_status = "Вхожу в комнату " + normalized + "...";
        room_joining = true;
        const std::string token = account_token;
        room_join_future = std::async(std::launch::async, [token, normalized] { return mp::join_room(token, normalized); });
    }

    void begin_host_game() {
        if (!host_room.ready || host_room.active || pending_session || running()) return;
        SessionRequest request;
        request.root = root;
        request.network = true;
        request.address = "127.0.0.1:" + std::to_string(host_room.localPort);
        request.nick = host_room.nick;
        request.console = false;
        request.host = true;
        request.password = host_room.password;
        request.minutes = std::clamp(host_room.minutes, 0, 24 * 60 - 1);
        request.season = std::clamp(host_room.season, 0, 3);
        request.weather = std::clamp(host_room.weather, 0, 3);
        request.start_view = 1;
        request.sound = sound;
        request.volume = volume;
        request.title = "Комната " + host_room.roomId;
        pending_session = request;
        host_room.active = true;
        network_game = true;
        cancelled = false;
        net_address = "комната " + host_room.roomId;
        net_nick = request.nick;
        net_step = NetStep::connecting;
        net_reason.clear();
        net_detail.clear();
        net_error.clear();
        room_status = "Комната " + host_room.roomId + ": запускаю игру.";
    }

    // The workers of the multiplayer page: the public rooms, a created room,
    // a join ticket, the host's heartbeat and the local server's readiness.
    void poll_rooms() {
        const auto now = std::chrono::steady_clock::now();
        if (rooms_future.valid() && rooms_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto generation = rooms_future_generation;
            auto result = rooms_future.get();
            if (generation == rooms_generation) {
                rooms_result = std::move(result);
                rooms_fetched = now;
                rooms_fetched_once = true;
                rooms_error = rooms_result.ok ? std::string() : rooms_result.error;
            }
        }
        if (room_create_future.valid() && room_create_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto result = room_create_future.get();
            room_creating = false;
            room_status.clear();
            if (!result.ok) {
                room_error = result.error;
                room_error_status = result.status;
            } else {
                host_room = HostRoom{};
                host_room.roomId = result.roomId;
                host_room.hostSecret = result.hostSecret;
                host_room.dataHost = result.dataHost;
                host_room.nativeDataPort = result.nativeDataPort > 0 ? result.nativeDataPort : result.dataPort;
                host_room.route = room_route >= 0 && room_route < static_cast<int>(routes.size()) ? routes[static_cast<std::size_t>(room_route)] : std::string();
                host_room.is_public = room_create_public;
                host_room.totalPlayers = room_pending_players;
                host_room.maxPlayers = room_pending_players - 1;
                host_room.minutes = room_pending_minutes;
                host_room.season = room_pending_season;
                host_room.weather = room_pending_weather;
                host_room.dynamic_weather = room_pending_dynamic_weather;
                host_room.expiresAt = result.expiresAt;
                ++rooms_generation;
                rooms_fetched_once = false;
                spawn_host_server();
            }
        }
        if (room_join_future.valid() && room_join_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto result = room_join_future.get();
            room_joining = false;
            room_status.clear();
            if (!result.ok) {
                room_error = result.error;
                room_error_status = result.status;
            } else if (!pending_session && !running()) {
                SessionRequest request;
                request.root = root;
                request.network = true;
                request.address = mp::relay_data_address(result.dataHost, result.nativeDataPort, result.dataPort);
                request.nick = account_nick();
                request.console = false;
                request.host = false;
                request.relay_room = result.roomId;
                request.relay_ticket = result.ticket;
                request.start_view = 1;
                request.sound = sound;
                request.volume = volume;
                request.title = "Комната " + result.roomId;
                pending_session = request;
                network_game = true;
                cancelled = false;
                net_address = result.roomId;
                net_nick = request.nick;
                net_step = NetStep::connecting;
                net_reason.clear();
                net_detail.clear();
                net_error.clear();
                status = "Комната " + result.roomId + ": подключаюсь.";
            }
        }
        if (room_heartbeat_future.valid() && room_heartbeat_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const auto beat = room_heartbeat_future.get();
            if (beat.ok) {
                host_room.players = beat.players;
                host_room.maxPlayers = beat.maxPlayers;
                host_room.totalPlayers = beat.maxPlayers + 1;
                host_room.expiresAt = beat.expiresAt;
            } else if (!host_room.active && !host_room.error.empty()) {
                // Keep the first error; the room will expire on the relay.
            }
        }
        // The room lives while the host sends heartbeats: keep them going
        // while the local server is still loading the route.
        if (!host_room.roomId.empty()) {
            if (now >= host_room.next_heartbeat && !room_heartbeat_future.valid()) {
                host_room.next_heartbeat = now + std::chrono::seconds(10);
                const std::string token = account_token;
                const std::string room = host_room.roomId;
                room_heartbeat_future = std::async(std::launch::async, [token, room] { return mp::heartbeat_room(token, room); });
            }
        }
        if (host_room.preparing) {
            if (now < host_room.next_port_check) return;
            host_room.next_port_check = now + std::chrono::milliseconds(100);
#ifdef _WIN32
            if (host_room.server_process && WaitForSingleObject(host_room.server_process, 0) == WAIT_OBJECT_0) {
                DWORD code = 0;
                GetExitCodeProcess(host_room.server_process, &code);
                CloseHandle(host_room.server_process);
                host_room.server_process = nullptr;
                const std::string error = trf("Сервер комнаты завершился (код %lu): см. mp_host_server.log.", static_cast<unsigned long>(code));
                close_host_room(true);
                room_error = error;
                return;
            }
#endif
            if (host_room.localPort > 0 && local_port_open(static_cast<std::uint16_t>(host_room.localPort))) {
                host_room.preparing = false;
                host_room.ready = true;
                room_status.clear();
                status = "Комната " + host_room.roomId + " готова.";
                ++rooms_generation;
                rooms_fetched_once = false;
            }
            return;
        }
    }

    void poll() {
        poll_account();
        poll_rooms();
        if (const auto now = std::chrono::steady_clock::now(); now >= next_situation_scan) {
            next_situation_scan = now + std::chrono::milliseconds(1500);
            refresh_situations();
            refresh_saves();
        }
#ifdef _WIN32
        if (!process) return;
        const bool ended = WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
        const auto now = std::chrono::steady_clock::now();
        if (joining() && !cancelled && (ended || now >= next_log_check)) {
            next_log_check = now + std::chrono::milliseconds(250);
            read_log();
        }
        if (!ended) return;
        DWORD code = 0;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        process = nullptr;
        // Situations saved in the game are there at once.
        refresh_situations();
        add_built_routes();
        // The game's panel may have changed it.
        fps_limit = viewer::clamp_fps_limit(remembered_int("fps_limit", 0));
        window_mode = viewer::parse_window_mode(remembered("window_mode").value_or("")).value_or(viewer::WindowMode::fullscreen);
        load_graphics();
        if (cancelled) {
            net_step = NetStep::none;
            status = tr("The connection was cancelled.");
        } else if (!network_game || net_step != NetStep::failed) {
            // A failed join keeps its status: it says why.
            net_step = NetStep::none;
            status = code == static_cast<DWORD>(viewer::exit_code::server_gone) ? std::string(tr("The server stopped: the network game is over."))
                   : code == static_cast<DWORD>(viewer::exit_code::device_lost)
                       ? std::string(tr("The video card reset the game's graphics. If it happens again, try another API in Graphics."))
                   : code == 0 ? std::string(tr("The game is over."))
                               : viewer::trf("The game ended with code %lu: see openrts.log in %s.", static_cast<unsigned long>(code),
                                             utf8(viewer::user_data_directory()).c_str());
        }
#endif
    }

#ifdef OPENRTS_HAS_IMGUI
    void draw_home();
    void draw_solo();
    void draw_settings_page();
    void draw_multiplayer();
    void draw_account();
    void draw_ban();
    void draw_soon();
    void draw_footer(ImDrawList* draw, float scale, ImVec2 display);
    void draw_tabs();
    void draw_single(float height);
    void draw_network(float height);
    void draw_settings(float height);
    void draw_sound_settings(float height);
    void draw_graphics(float height);
    void draw_info(float height);
    void draw_bar(float button_width, float button_height, float status_height);
#endif
};

#ifdef OPENRTS_HAS_IMGUI
// The clock and the date of the header (the mockup's right side).
[[nodiscard]] std::pair<std::string, std::string> header_clock() {
    const auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char time[8]{};
    std::snprintf(time, sizeof time, "%02d:%02d", local.tm_hour, local.tm_min);
    constexpr const char* months[] = {"января", "февраля", "марта", "апреля", "мая", "июня",
                                      "июля", "августа", "сентября", "октября", "ноября", "декабря"};
    char date[64]{};
    std::snprintf(date, sizeof date, "%d %s %d", local.tm_mday, months[std::clamp(local.tm_mon, 0, 11)], local.tm_year + 1900);
    return {time, date};
}

// The site's human-readable "Должность" (lk.html): its own text when the
// account has one, otherwise a Russian title instead of the raw role.
[[nodiscard]] std::string position_title(const std::string& position, const std::string& role) {
    if (!position.empty()) return position;
    if (role == "admin") return "Администратор";
    if (role == "manager") return "Менеджер";
    if (role == "developer") return "Разработчик";
    if (role == "instructor") return "Инструктор";
    if (role == "organizer") return "Организатор";
    return "Участник проекта";
}

void Launcher::State::draw_footer(ImDrawList* draw, const float scale, const ImVec2 display) {
    const auto y = display.y - 38.0f * scale;
    const auto left = std::string("DARK TEAM  /  Build: v.") + std::string(core::version());
    label(draw, ui::small_font(), 12.0f * scale, {72.0f * scale, y}, dim, left);

    struct Link {
        const char* text;
        const char* url;
    };
    constexpr Link links[] = {{"Github ↗", "https://github.com/davydov-dt/DTRE"},
                              {"Discord ↗", "https://discord.gg/j8pkDAB4be"},
                              {"Telegram ↗", "https://t.me/darkteamdev"},
                              {"ВКонтакте ↗", "https://vk.com/darkteamdev"},
                              {"dark-team.ru ↗", "https://dark-team.ru"}};
    float right = display.x - 72.0f * scale;
    for (int i = static_cast<int>(std::size(links)) - 1; i >= 0; --i) {
        const auto text = std::string(links[i].text);
        const auto measured = label_size(ui::small_font(), 12.0f * scale, text);
        const auto area = Rect{{right - measured.x, y - 2.0f * scale}, {right, y + measured.y + 2.0f * scale}};
        ImGui::SetCursorScreenPos(area.min);
        ImGui::PushID(i + 100);
        const bool pressed = ImGui::InvisibleButton("##link", {area.width(), area.height()});
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        label(draw, ui::small_font(), 12.0f * scale, area.min, hovered ? white : grey, text);
        if (pressed) open_link(links[i].url);
        right -= measured.x + 22.0f * scale;
    }
}

void Launcher::State::draw_home() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;

    auto* cache = images.get();
    const auto background = fs::path(image_dir) / "station.png";
    picture(draw, cache ? cache->load(background) : nullptr, cache ? cache->size(background) : std::pair{0, 0}, {{0, 0}, display}, 0.0f);
    draw->AddRectFilled({0, 0}, display, rgb(10, 12, 16, 242));

    const auto [clock, date] = header_clock();
    label(draw, ui::brand_font(), 34.0f * scale, {margin, 48.0f * scale}, white, "DARK TEAM RAILWAY ENGINE");
    label(draw, ui::body_font(), 14.0f * scale, {margin + 1.0f * scale, 92.0f * scale}, grey, "Инновации в движении");

    const auto top_right = display.x - margin;
    const ImVec2 avatar_centre{top_right - 274.0f * scale, 82.0f * scale};
    const auto clock_size = label_size(ui::clock_font(), 29.0f * scale, clock);
    const auto date_size = label_size(ui::small_font(), 12.0f * scale, date);
    const auto clock_block = clock_size.y + 6.0f * scale + date_size.y;
    const auto clock_top = avatar_centre.y - clock_block * 0.5f;
    label_right(draw, ui::clock_font(), 29.0f * scale, top_right - 330.0f * scale, clock_top, white, clock);
    label_right(draw, ui::small_font(), 12.0f * scale, top_right - 330.0f * scale, clock_top + clock_size.y + 6.0f * scale, grey, date);
    draw->AddLine({top_right - 304.0f * scale, avatar_centre.y - 26.0f * scale},
                  {top_right - 304.0f * scale, avatar_centre.y + 26.0f * scale}, rgb(255, 255, 255, 38), 1.0f);
    draw->AddCircleFilled(avatar_centre, 22.0f * scale, rgb(42, 46, 55), 44);
    label_centered(draw, ui::heading_font(), 18.0f * scale, avatar_centre, white, account_name.empty() ? "Г" : "D");

    const auto player_name = account_name.empty() ? std::string("Гость") : account_name;
    const auto player_level = account_name.empty() ? std::string("Уровень 0") : position_title(account_position, account_role);
    const auto name_size = label_size(ui::button_font(), 14.0f * scale, player_name);
    const auto level_size = label_size(ui::small_font(), 11.0f * scale, player_level);
    const auto name_block = name_size.y + 3.0f * scale + level_size.y;
    const auto name_top = avatar_centre.y - name_block * 0.5f;
    label(draw, ui::button_font(), 14.0f * scale, {top_right - 240.0f * scale, name_top}, white, player_name);
    label(draw, ui::small_font(), 11.0f * scale, {top_right - 240.0f * scale, name_top + name_size.y + 3.0f * scale}, dim,
          player_level);
    const auto account = Rect{{top_right - 132.0f * scale, avatar_centre.y - 22.0f * scale},
                              {top_right, avatar_centre.y + 22.0f * scale}};
    if (header_button(draw, "##account", account, account_name.empty() ? "Войти" : "Выход", scale, account_hover)) page = Page::account;

    const auto content = Rect{{margin, 156.0f * scale}, {display.x - margin, display.y - 88.0f * scale}};
    const auto gap = 24.0f * scale;
    const auto row1 = content.height() * (452.0f / 836.0f);
    const auto first = content.width() * (1072.0f / 1776.0f);
    // The second row's three cards share what the gaps leave: 616, 616 and 496 px.
    const auto row2_width = content.width() - 2.0f * gap;
    const auto third = row2_width * (616.0f / 1728.0f);
    const auto fourth = third;
    const auto fifth = row2_width - third - fourth;

    const auto load = [&](const char* name) {
        if (!cache) return WGPUTextureView{};
        return cache->load(fs::path(image_dir) / name);
    };
    const auto pixels_of = [&](const char* name) {
        return cache ? cache->size(fs::path(image_dir) / name) : std::pair{0, 0};
    };

    if (draw_card(draw, "card1", {content.min, {content.min.x + first, content.min.y + row1}}, "01", "Машинист",
                  "Займите место за пультом. Ваш первый рейс начинается здесь", load("cab.png"), pixels_of("cab.png"), true, false,
                  true, card_hover[0], scale)) {
        page = Page::solo;
    }
    if (draw_card(draw, "card2", {{content.min.x + first + gap, content.min.y}, {content.max.x, content.min.y + row1}}, "02", "Редактор",
                  "Создавайте составы и собственные сценарии", load("field.png"), pixels_of("field.png"), false, false, true,
                  card_hover[1], scale)) {
        open_editor();
    }
    const auto row2_top = content.min.y + row1 + gap;
    if (draw_card(draw, "card3", {{content.min.x, row2_top}, {content.min.x + third, content.max.y}}, "03", "Мультиплеер",
                  "Общий маршрут. Настоящее РП", load("station.png"), pixels_of("station.png"), false, false, true, card_hover[2], scale)) {
        page = Page::multiplayer;
    }
    (void)draw_card(draw, "card4", {{content.min.x + third + gap, row2_top}, {content.min.x + third + gap + fourth, content.max.y}}, "04",
                    "Депо", "Обучение управлению", load("emu.png"), pixels_of("emu.png"), false, true, false, card_hover[3], scale);

    // Settings: no picture, the mockup's list of rows.
    const Rect settings_box{{content.max.x - fifth, row2_top}, {content.max.x, content.max.y}};
    draw->AddRectFilled(settings_box.min, settings_box.max, card_fill, 24.0f * scale);
    draw->AddRect(settings_box.min, settings_box.max, card_line, 24.0f * scale);
    label(draw, ui::small_font(), 14.0f * scale, {settings_box.min.x + 28.0f * scale, settings_box.min.y + 35.0f * scale}, dim, "05");
    label(draw, ui::heading_font(), 28.0f * scale, {settings_box.min.x + 55.0f * scale, settings_box.min.y + 27.0f * scale}, white,
          "Настройки");
    constexpr const char* rows[] = {"Графика", "Звук", "Интерфейс", "Улучшения", "Управление"};
    const auto row_top = settings_box.min.y + 92.0f * scale;
    const Rect settings_head{{settings_box.min.x + 20.0f * scale, settings_box.min.y + 16.0f * scale},
                             {settings_box.max.x - 20.0f * scale, row_top - 4.0f * scale}};
    ImGui::SetCursorScreenPos(settings_head.min);
    const bool settings_head_pressed = ImGui::InvisibleButton("##settings_head", {settings_head.width(), settings_head.height()});
    if (settings_head_pressed) {
        page = Page::settings;
        settings_section = 0;
    }
    const auto row_height = (settings_box.height() - 116.0f * scale) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        const Rect row{{settings_box.min.x + 20.0f * scale, row_top + row_height * static_cast<float>(i)},
                       {settings_box.max.x - 20.0f * scale, row_top + row_height * static_cast<float>(i) + row_height}};
        ImGui::SetCursorScreenPos(row.min);
        ImGui::PushID(i + 20);
        const bool pressed = ImGui::InvisibleButton("##row", {row.width(), row.height()});
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const auto row_text = label_size(ui::body_font(), 15.0f * scale, rows[i]);
        label(draw, ui::body_font(), 15.0f * scale, {row.min.x + 8.0f * scale, row.centre().y - row_text.y * 0.5f},
              hovered ? white : grey, rows[i]);
        arrow_up_right(draw, {row.max.x - 15.0f * scale, row.centre().y}, 12.0f * scale,
                       hovered ? white : dim, 1.5f * scale);
        if (pressed) {
            page = Page::settings;
            settings_section = i == 0 ? 1 : i == 1 ? 3 : i == 2 ? 0 : i == 4 ? 2 : 4;
        }
    }

    draw_footer(draw, scale, display);
}

void Launcher::State::draw_solo() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;
    const auto background = fs::path(image_dir) / "station.png";
    auto* cache = images.get();
    picture(draw, cache ? cache->load(background) : nullptr, cache ? cache->size(background) : std::pair{0, 0}, {{0, 0}, display}, 0.0f);
    draw->AddRectFilled({0, 0}, display, rgb(10, 12, 16, 238));

    const auto [clock, date] = header_clock();
    const Rect header{{margin, 26.0f * scale}, {display.x - margin, 94.0f * scale}};
    bool back = false, account_clicked = false;
    page_heading(draw, header, "Машинист", "Маршрут, локомотив, состав и условия поездки", scale, clock, date, account_name, account_hover, back,
                 account_clicked);
    if (back) page = Page::home;
    if (account_clicked) page = Page::account;

    const auto top = 128.0f * scale;
    const auto bottom = display.y - 116.0f * scale;
    ImGui::SetCursorScreenPos({margin, top});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::BeginChild("##solo_setup", {display.x - margin * 2.0f, bottom - top}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    draw_single(ImGui::GetContentRegionAvail().y);
    ImGui::EndChild();

    const auto button = Rect{{display.x - margin - 250.0f * scale, bottom + 14.0f * scale}, {display.x - margin, bottom + 58.0f * scale}};
    start_hover += ((ImGui::IsMouseHoveringRect(button.min, button.max) && ready() ? 1.0f : 0.0f) - start_hover) *
                   (std::min)(1.0f, ImGui::GetIO().DeltaTime * 12.0f);
    ImGui::SetCursorScreenPos(button.min);
    ImGui::BeginDisabled(!ready());
    const bool start = ImGui::InvisibleButton("##start", {button.width(), button.height()});
    ImGui::EndDisabled();
    draw->AddRectFilled(button.min, button.max, ready() ? rgb(247, 248, 250) : rgb(45, 48, 55), 12.0f * scale);
    const auto start_text = std::string("Начать поездку  →");
    const auto measured = label_size(ui::button_font(), 15.0f * scale, start_text);
    label(draw, ui::button_font(), 15.0f * scale, {button.centre().x - measured.x * 0.5f, button.centre().y - measured.y * 0.5f},
          ready() ? rgb(19, 21, 25) : dim, start_text);
    if (start) begin_session();

    if (!ready()) {
        label(draw, ui::small_font(), 12.0f * scale, {margin, button.centre().y - 8.0f * scale}, grey,
              "Выберите маршрут и состав, чтобы начать");
    } else if (!status.empty()) {
        label(draw, ui::small_font(), 12.0f * scale, {margin, button.centre().y - 8.0f * scale}, grey, status);
    }
}

void Launcher::State::draw_settings_page() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;
    const auto background = fs::path(image_dir) / "station.png";
    auto* cache = images.get();
    picture(draw, cache ? cache->load(background) : nullptr, cache ? cache->size(background) : std::pair{0, 0}, {{0, 0}, display}, 0.0f);
    draw->AddRectFilled({0, 0}, display, rgb(10, 12, 16, 242));

    const auto [clock, date] = header_clock();
    const Rect header{{margin, 26.0f * scale}, {display.x - margin, 94.0f * scale}};
    bool back = false, account_clicked = false;
    page_heading(draw, header, "Настройки", "Игра, графика и управление", scale, clock, date, account_name, account_hover, back, account_clicked);
    if (back) {
        if (embedded_settings) embedded_back = true;
        else page = Page::home;
    }
    if (account_clicked && !embedded_settings) page = Page::account;

    const auto top = 128.0f * scale;
    const auto bottom = display.y - 80.0f * scale;
    const auto side_width = 260.0f * scale;
    const Rect side{{margin, top}, {margin + side_width, bottom}};
    draw->AddRectFilled(side.min, side.max, card_fill, 22.0f * scale);
    draw->AddRect(side.min, side.max, card_line, 22.0f * scale, 0, 1.0f);
    constexpr const char* sections[] = {"Игра", "Графика", "Управление", "Звук", "Улучшения"};
    for (int i = 0; i < 5; ++i) {
        const Rect row{{side.min.x + 10.0f * scale, side.min.y + 12.0f * scale + static_cast<float>(i) * 46.0f * scale},
                       {side.max.x - 10.0f * scale, side.min.y + 50.0f * scale + static_cast<float>(i) * 46.0f * scale}};
        ImGui::SetCursorScreenPos(row.min);
        ImGui::PushID(i + 400);
        const bool pressed = ImGui::InvisibleButton("##section", {row.width(), row.height()});
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (settings_section == i) draw->AddRectFilled(row.min, row.max, rgb(255, 255, 255, 14), 10.0f * scale);
        const auto section_size = label_size(ui::button_font(), 14.0f * scale, sections[i]);
        label(draw, ui::button_font(), 14.0f * scale, {row.min.x + 14.0f * scale, row.centre().y - section_size.y * 0.5f},
              settings_section == i || hovered ? white : grey, sections[i]);
        if (pressed) settings_section = i;
    }

    const auto content_left = side.max.x + 24.0f * scale;
    const auto content_height = bottom - top;
    ImGui::SetCursorScreenPos({content_left, top});
    ImGui::PushFont(ui::body_font());
    switch (settings_section) {
    case 1: draw_graphics(content_height); break;
    case 2: draw_info(content_height); break;
    case 3: draw_sound_settings(content_height); break;
    case 4:
        if (ImGui::BeginChild("##ace_card", {0.0f, content_height}, panel_flags)) draw_ace_settings();
        ImGui::EndChild();
        break;
    default: draw_settings(content_height); break;
    }
    ImGui::PopFont();
}

void Launcher::State::draw_account() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;
    const auto background = fs::path(image_dir) / "station.png";
    auto* cache = images.get();
    picture(draw, cache ? cache->load(background) : nullptr, cache ? cache->size(background) : std::pair{0, 0}, {{0, 0}, display}, 0.0f);
    draw->AddRectFilled({0, 0}, display, rgb(10, 12, 16, 242));

    const auto [clock, date] = header_clock();
    const Rect header{{margin, 26.0f * scale}, {display.x - margin, 94.0f * scale}};
    bool back = false, account_clicked = false;
    page_heading(draw, header, "Профиль", account_name.empty() ? "Вход в аккаунт dark-team.ru" : "Аккаунт dark-team.ru", scale, clock,
                 date, account_name, account_hover, back, account_clicked);
    if (back) page = Page::home;

    const bool logged = !account_name.empty() && !account_token.empty();
    const auto width = 720.0f * scale;
    const auto height = (logged ? 390.0f : 480.0f) * scale;
    const Rect box{{(display.x - width) * 0.5f, (display.y - height) * 0.5f}, {(display.x + width) * 0.5f, (display.y + height) * 0.5f}};
    draw->AddRectFilled(box.min, box.max, card_fill, 24.0f * scale);
    draw->AddRect(box.min, box.max, card_line, 24.0f * scale);

    const ImVec2 avatar{box.centre().x, box.min.y + 76.0f * scale};
    draw->AddCircleFilled(avatar, 42.0f * scale, rgb(42, 46, 55), 48);
    label_centered(draw, ui::heading_font(), 32.0f * scale, avatar, white, logged ? "D" : "Г");

    ImGui::PushFont(ui::body_font());
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {14.0f * scale, 11.0f * scale});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{1.0f, 1.0f, 1.0f, 0.06f});
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4{1.0f, 1.0f, 1.0f, 0.10f});
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4{1.0f, 1.0f, 1.0f, 0.14f});
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.97f, 0.97f, 0.98f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImVec4{0.55f, 0.57f, 0.61f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{1.0f, 1.0f, 1.0f, 0.14f});
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{1.0f, 1.0f, 1.0f, 0.12f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{1.0f, 1.0f, 1.0f, 0.20f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{1.0f, 1.0f, 1.0f, 0.26f});

    const auto left = box.min.x + 40.0f * scale;
    const auto field_width = box.width() - 80.0f * scale;
    const auto error_colour = ImVec4{0.95f, 0.42f, 0.42f, 1.0f};

    if (logged) {
        const auto title_size = label_size(ui::heading_font(), 30.0f * scale, account_name);
        label(draw, ui::heading_font(), 30.0f * scale, {box.centre().x - title_size.x * 0.5f, box.min.y + 132.0f * scale}, white,
              account_name);
        const auto email = account_email_text.empty() ? std::string("Аккаунт dark-team.ru") : account_email_text;
        const auto email_size = label_size(ui::body_font(), 15.0f * scale, email);
        label(draw, ui::body_font(), 15.0f * scale, {box.centre().x - email_size.x * 0.5f, box.min.y + 170.0f * scale}, grey, email);
        const auto position_text = std::string("Должность: ") + position_title(account_position, account_role);
        const auto position_size = label_size(ui::small_font(), 15.0f * scale, position_text);
        label(draw, ui::small_font(), 15.0f * scale, {box.centre().x - position_size.x * 0.5f, box.min.y + 202.0f * scale}, dim,
              position_text);

        ImGui::SetCursorScreenPos({left, box.min.y + 252.0f * scale});
        if (ImGui::Button("Профиль на сайте ↗", {field_width, 46.0f * scale})) open_link("https://dark-team.ru/lk");
        ImGui::SetCursorScreenPos({left, box.min.y + 310.0f * scale});
        if (ImGui::Button(account_busy ? "Выход..." : "Выйти из аккаунта", {field_width, 46.0f * scale}) && !account_busy)
            account_logout_clicked();
    } else {
        label(draw, ui::heading_font(), 26.0f * scale, {left, box.min.y + 132.0f * scale}, white, "Вход в аккаунт");
        label(draw, ui::body_font(), 14.0f * scale, {left, box.min.y + 170.0f * scale}, grey,
              "Аккаунт dark-team.ru нужен для мультиплеера.");

        ImGui::SetCursorScreenPos({left, box.min.y + 204.0f * scale});
        ImGui::SetNextItemWidth(field_width);
        ImGui::InputTextWithHint("##account_email", "Email или ник", account_email.data(), account_email.size());
        ImGui::SetCursorScreenPos({left, box.min.y + 264.0f * scale});
        ImGui::SetNextItemWidth(field_width);
        const bool submit = ImGui::InputTextWithHint("##account_password", "Пароль", account_password.data(), account_password.size(),
                                                     ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);

        ImGui::SetCursorScreenPos({left, box.min.y + 324.0f * scale});
        ImGui::BeginDisabled(account_busy);
        if (ImGui::Button(account_busy ? "Вход..." : "Войти", {field_width, 46.0f * scale})) start_account_login();
        ImGui::EndDisabled();
        if (submit) start_account_login();

        ImGui::SetCursorScreenPos({left, box.min.y + 382.0f * scale});
        if (ImGui::Button("Регистрация на сайте", {field_width, 40.0f * scale})) open_link("https://dark-team.ru/register");

        if (!account_error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, error_colour);
            ImGui::SetCursorScreenPos({left, box.min.y + 434.0f * scale});
            ImGui::PushTextWrapPos(left + field_width);
            ImGui::TextWrapped("%s", account_error.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
    }

    ImGui::PopStyleColor(9);
    ImGui::PopStyleVar(2);
    ImGui::PopFont();
}

void Launcher::State::draw_ban() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    draw->AddRectFilled({0, 0}, display, rgb(8, 9, 12, 255));
    const auto width = 620.0f * scale;
    const auto height = 300.0f * scale;
    const Rect box{{(display.x - width) * 0.5f, (display.y - height) * 0.5f},
                   {(display.x + width) * 0.5f, (display.y + height) * 0.5f}};
    draw->AddRectFilled(box.min, box.max, card_fill, 24.0f * scale);
    draw->AddRect(box.min, box.max, rgb(220, 70, 70, 160), 24.0f * scale, 0, 1.0f * scale);
    const auto title = std::string("Доступ ограничен");
    const auto title_size = label_size(ui::heading_font(), 28.0f * scale, title);
    label(draw, ui::heading_font(), 28.0f * scale, {box.centre().x - title_size.x * 0.5f, box.min.y + 38.0f * scale}, white, title);
    const auto subtitle = std::string("Этот компьютер заблокирован на dark-team.ru.");
    const auto subtitle_size = label_size(ui::body_font(), 15.0f * scale, subtitle);
    label(draw, ui::body_font(), 15.0f * scale, {box.centre().x - subtitle_size.x * 0.5f, box.min.y + 88.0f * scale}, grey,
          subtitle);
    const auto reason = account_ban_reason.empty() ? std::string("Причина не указана.") : account_ban_reason;
    const auto reason_size = label_size(ui::body_font(), 15.0f * scale, reason);
    label(draw, ui::body_font(), 15.0f * scale, {box.centre().x - reason_size.x * 0.5f, box.min.y + 124.0f * scale},
          rgb(235, 110, 110, 255), reason);
    ImGui::PushFont(ui::body_font());
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.97f, 0.98f, 0.99f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{1.0f, 1.0f, 1.0f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.86f, 0.88f, 0.92f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.075f, 0.082f, 0.098f, 1.0f});
    ImGui::SetCursorScreenPos({box.centre().x - 110.0f * scale, box.min.y + 210.0f * scale});
    if (ImGui::Button("Проверить снова", {220.0f * scale, 42.0f * scale})) start_ban_check();
    ImGui::PopStyleColor(4);
    ImGui::PopFont();
}

void Launcher::State::draw_soon() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;
    const auto background = fs::path(image_dir) / "station.png";
    auto* cache = images.get();
    picture(draw, cache ? cache->load(background) : nullptr, cache ? cache->size(background) : std::pair{0, 0}, {{0, 0}, display}, 0.0f);
    draw->AddRectFilled({0, 0}, display, rgb(10, 12, 16, 242));

    const char* names[] = {"Мультиплеер", "Депо", "Редактор"};
    const char* lines[] = {"Совместные поездки на серверах dark-team.ru", "Подвижной состав и раскраски", "Создание и правка маршрутов"};
    const auto [clock, date] = header_clock();
    const Rect header{{margin, 26.0f * scale}, {display.x - margin, 94.0f * scale}};
    bool back = false, account_clicked = false;
    page_heading(draw, header, names[std::clamp(soon_kind, 0, 2)], lines[std::clamp(soon_kind, 0, 2)], scale, clock, date, account_name,
                 account_hover, back, account_clicked);
    if (back) page = Page::home;

    const auto width = 620.0f * scale;
    const auto height = 220.0f * scale;
    const Rect box{{(display.x - width) * 0.5f, (display.y - height) * 0.5f}, {(display.x + width) * 0.5f, (display.y + height) * 0.5f}};
    draw->AddRectFilled(box.min, box.max, card_fill, 24.0f * scale);
    draw->AddRect(box.min, box.max, card_line, 24.0f * scale);
    soon_badge(draw, {box.centre().x - 41.4f * scale, box.min.y + 42.0f * scale}, scale * 1.15f, 1.0f);
    const auto text = std::string("Раздел появится в одном из следующих обновлений.");
    const auto measured = label_size(ui::body_font(), 15.0f * scale, text);
    label(draw, ui::body_font(), 15.0f * scale, {box.centre().x - measured.x * 0.5f, box.min.y + 110.0f * scale}, grey, text);
    const auto sub = std::string("Следите за новостями в Discord и Telegram.");
    const auto sub_size = label_size(ui::small_font(), 13.0f * scale, sub);
    label(draw, ui::small_font(), 13.0f * scale, {box.centre().x - sub_size.x * 0.5f, box.min.y + 142.0f * scale}, dim, sub);
}

// The multiplayer page: the site's next event on the left, the one server
// every game joins on the right (mp.dark-team.ru, its port 800).
void Launcher::State::draw_multiplayer() {
    auto* draw = ImGui::GetWindowDrawList();
    const auto display = ImGui::GetIO().DisplaySize;
    const auto scale = menu_scale();
    const auto margin = 72.0f * scale;

    const auto [clock, date] = header_clock();
    const Rect header{{margin, 26.0f * scale}, {display.x - margin, 94.0f * scale}};
    bool back = false, account_clicked = false;
    page_heading(draw, header, "Мультиплеер", "Официальные и пользовательские мультиплееры", scale, clock, date, account_name,
                 account_hover, back, account_clicked);
    if (back) page = Page::home;
    if (account_clicked) page = Page::account;

    // The page's inner tabs: the official multiplayer of the site and the
    // shared server, or the user multiplayer rooms of the relay.
    {
        const float tab_width = 600.0f * scale;
        const Rect area{{margin, 104.0f * scale}, {margin + tab_width, 144.0f * scale}};
        draw->AddRectFilled(area.min, area.max, rgb(255, 255, 255, 9), 12.0f * scale);
        draw->AddRect(area.min, area.max, rgb(255, 255, 255, 32), 12.0f * scale);
        const char* names[2] = {"Официальные мультиплееры", "Пользовательские мультиплееры"};
        const float half = area.width() * 0.5f;
        for (int i = 0; i < 2; ++i) {
            const Rect box{{area.min.x + half * static_cast<float>(i), area.min.y},
                           {area.min.x + half * static_cast<float>(i + 1), area.max.y}};
            const float target = ImGui::IsMouseHoveringRect(box.min, box.max) ? 1.0f : 0.0f;
            mp_tab_hover[i] += (target - mp_tab_hover[i]) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
            ImGui::SetCursorScreenPos(box.min);
            ImGui::PushID(910 + i);
            if (ImGui::InvisibleButton("##mp_page_tab", {box.width(), box.height()})) mp_tab = i;
            ImGui::PopID();
            const ImVec2 inside_min{box.min.x + 2.0f * scale, box.min.y + 2.0f * scale};
            const ImVec2 inside_max{box.max.x - 2.0f * scale, box.max.y - 2.0f * scale};
            if (mp_tab == i)
                draw->AddRectFilled(inside_min, inside_max, rgb(247, 248, 250), 10.0f * scale);
            else if (mp_tab_hover[i] > 0.01f)
                draw->AddRectFilled(inside_min, inside_max, rgb(255, 255, 255, static_cast<int>(8.0f + 12.0f * mp_tab_hover[i])),
                                    10.0f * scale);
            const auto text_size = label_size(ui::button_font(), 14.0f * scale, names[i]);
            label(draw, ui::button_font(), 14.0f * scale, {box.centre().x - text_size.x * 0.5f, box.centre().y - text_size.y * 0.5f},
                  mp_tab == i ? rgb(19, 21, 25) : mp_tab_hover[i] > 0.5f ? white : grey, names[i]);
        }
    }

    // One request at a time; the answer is refreshed every minute.
    const auto now = std::chrono::steady_clock::now();
    if (mp_future.valid() && mp_future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        mp_result = mp_future.get();
        mp_fetched = now;
        mp_fetched_once = true;
    }
    const bool busy = mp_future.valid();
    if (!busy && (!mp_fetched_once || now - mp_fetched > std::chrono::seconds(60))) {
        const std::string token = account_token;
        mp_future = std::async(std::launch::async, [token] { return mp::fetch_current(token); });
    }
    // The public rooms of the relay: refreshed while their tab is open.
    if (mp_tab != 1) {
        rooms_fetched_once = false;
    } else if (!account_token.empty() && !rooms_future.valid() &&
               (!rooms_fetched_once || now - rooms_fetched > std::chrono::seconds(15))) {
        const std::string token = account_token;
        rooms_future_generation = ++rooms_generation;
        rooms_future = std::async(std::launch::async, [token] { return mp::list_rooms(token); });
    }

    const auto top = 164.0f * scale;
    const auto bottom = display.y - 64.0f * scale;
    const auto gap = 22.0f * scale;
    const auto pad = 26.0f * scale;
    const auto right_width = 400.0f * scale;
    const auto content_width = display.x - margin * 2.0f;
    const auto left_width = content_width - gap - right_width;
    const auto available = bottom - top;
    const auto h3 = 96.0f * scale;
    const auto h1 = (std::min)(520.0f * scale, available * 0.50f);
    const auto h2 = (std::max)(120.0f * scale, available - h1 - h3 - 2.0f * gap);
    const auto total = h1 + h2 + h3 + 2.0f * gap;
    const auto row1 = top + (std::max)(0.0f, (available - total) * 0.5f);
    const auto row2 = row1 + h1 + gap;
    const auto row3 = row2 + h2 + gap;

    Rect event_box{}, outfits_box{}, server_box{}, how_box{}, cta_box{};
    Rect public_box{}, side_box{};
    if (mp_tab == 0) {
        event_box = {{margin, row1}, {margin + left_width, row1 + h1}};
        outfits_box = {{margin, row2}, {margin + left_width, row2 + h2}};
        server_box = {{margin + left_width + gap, row1}, {display.x - margin, row1 + h1}};
        how_box = {{margin + left_width + gap, row2}, {display.x - margin, row2 + h2}};
        cta_box = {{margin, row3}, {display.x - margin, row3 + h3}};
    } else {
        const auto side_width = right_width;
        const auto public_width = content_width - gap - side_width;
        public_box = {{margin, top}, {margin + public_width, bottom}};
        side_box = {{margin + public_width + gap, top}, {display.x - margin, bottom}};
    }

    // The menu's card look: a dark plate with a hairline and rounded corners.
    const auto card = [&](const Rect& box) {
        draw->AddRectFilled(box.min, box.max, card_fill, 22.0f * scale);
        draw->AddRect(box.min, box.max, card_line, 22.0f * scale, 0, 1.0f);
    };
    if (mp_tab == 0) {
        card(event_box);
        card(outfits_box);
        card(server_box);
        card(how_box);
        card(cta_box);
    } else {
        card(public_box);
        card(side_box);
    }

    const auto caption = [&](const Rect& box, const char* text, const float y) {
        if (auto* small = ui::small_font()) ImGui::PushFont(small);
        ImGui::SetCursorScreenPos({box.min.x + pad, y});
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.55f, 0.57f, 0.62f, 1.0f});
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        if (ui::small_font()) ImGui::PopFont();
    };

    // A filled button, or a quiet hairline one, in the menu's own colours.
    const auto plate = [&](const char* id, const Rect& box, const char* text, const bool enabled, const bool quiet) {
        ImGui::SetCursorScreenPos(box.min);
        ImGui::BeginDisabled(!enabled);
        const bool pressed = ImGui::InvisibleButton(id, {box.width(), box.height()});
        const bool hot = enabled && ImGui::IsItemHovered();
        ImGui::EndDisabled();
        draw->AddRectFilled(box.min, box.max,
                            quiet ? (hot ? rgb(255, 255, 255, 26) : rgb(255, 255, 255, 12))
                                  : (enabled ? (hot ? rgb(255, 255, 255) : rgb(247, 248, 250)) : rgb(38, 41, 48)),
                            12.0f * scale);
        if (quiet) draw->AddRect(box.min, box.max, hot ? card_line_hover : card_line, 12.0f * scale, 0, 1.0f);
        const auto colour = quiet ? (hot ? white : grey) : (enabled ? rgb(19, 21, 25) : dim);
        const auto size = label_size(ui::button_font(), 15.0f * scale, text);
        label(draw, ui::button_font(), 15.0f * scale, {box.centre().x - size.x * 0.5f, box.centre().y - size.y * 0.5f}, colour,
              text);
        return pressed && enabled;
    };

    const auto quiet_width = [&](const char* text) { return label_size(ui::button_font(), 15.0f * scale, text).x + 30.0f * scale; };

    float y = 0.0f;
    if (mp_tab == 0) {
    // The event: what and when, in the size the menu gives its headings.
    caption(event_box, "БЛИЖАЙШИЙ ОФИЦИАЛЬНЫЙ МУЛЬТИПЛЕЕР", event_box.min.y + 18.0f * scale);
    y = event_box.min.y + 46.0f * scale;
    const auto x = event_box.min.x + pad;
    ImGui::PushTextWrapPos(event_box.max.x - pad);
    if (!mp_fetched_once && busy) {
        ImGui::SetCursorScreenPos({x, y});
        hint("Запрашиваю расписание с dark-team.ru...");
    } else if (!mp_result.ok && !mp_result.no_event) {
        ImGui::SetCursorScreenPos({x, y});
        warning(("Сайт не ответил: " + mp_result.error + ".").c_str());
        const Rect again{{x, y + 34.0f * scale}, {x + quiet_width("Повторить"), y + 72.0f * scale}};
        if (plate("##mp_again", again, "Повторить", true, true)) {
            mp_fetched_once = false;
            mp_fetched = {};
        }
    } else if (mp_result.no_event) {
        ImGui::SetCursorScreenPos({x, y});
        hint("Сейчас официальный мультиплеер не назначен. Загляните позже: расписание появится здесь.");
    } else {
        const auto& event = mp_result.event;
        const auto shrink = [](std::string text) {
            if (const auto at = text.find('T'); at != std::string::npos) text[at] = ' ';
            if (text.size() > 3 && text.compare(text.size() - 3, 3, ":00") == 0) text.resize(text.size() - 3);
            return text;
        };
        if (auto* heading = ui::heading_font()) ImGui::PushFont(heading);
        ImGui::SetCursorScreenPos({x, y});
        ImGui::TextWrapped("%s", shrink(event.date).c_str());
        y = ImGui::GetItemRectMax().y + 4.0f * scale;
        ImGui::SetCursorScreenPos({x, y});
        ImGui::TextWrapped("%s", event.route.empty() ? "-" : event.route.c_str());
        y = ImGui::GetItemRectMax().y + 14.0f * scale;
        if (ui::heading_font()) ImGui::PopFont();

        const float label_width = std::clamp(left_width * 0.26f, 130.0f, 210.0f);
        ImGui::SetCursorScreenPos({x, y});
        if (begin_form("##mp_form", label_width)) {
            if (!event.type.empty()) {
                form_row("Тип");
                ImGui::TextUnformatted(event.type.c_str());
            }
            if (!event.power.empty()) {
                form_row("Тяга");
                ImGui::TextUnformatted(event.power.c_str());
            }
            if (!event.outfits_open.empty() || !event.outfits_close.empty()) {
                form_row("Наряды");
                ImGui::TextUnformatted((shrink(event.outfits_open) + " - " + shrink(event.outfits_close)).c_str());
            }
            ImGui::EndTable();
        }
        y = ImGui::GetItemRectMax().y + 8.0f * scale;

        std::string extras;
        const auto add_extra = [&extras](const bool on, const char* name) {
            if (!on) return;
            if (!extras.empty()) extras += ", ";
            extras += name;
        };
        add_extra(event.extra_freight, "грузовые");
        add_extra(event.extra_maneuver, "маневровые");
        add_extra(event.extra_postal, "почтовые");
        add_extra(event.extra_maintenance, "техническое обслуживание");
        if (!extras.empty()) {
            ImGui::SetCursorScreenPos({x, y});
            hint(("Дополнительно: " + extras + ".").c_str());
            y = ImGui::GetItemRectMax().y + 2.0f * scale;
        }
        if (event.allow_multi_outfit) {
            ImGui::SetCursorScreenPos({x, y});
            hint("Можно взять несколько нарядов.");
        }

        float link_x = x;
        const auto link = [&](const char* name, const std::string& url) {
            if (url.empty()) return;
            const Rect box{{link_x, event_box.max.y - 46.0f * scale}, {link_x + quiet_width(name), event_box.max.y - 14.0f * scale}};
            if (plate(name, box, name, true, true)) open_link(url.c_str());
            link_x = box.max.x + 10.0f * scale;
        };
        link("Расписание", event.schedule_link);
        link("Профиль", event.profile_link);
        link("САВПЭ", event.savpe_link);
        link("ПС", event.ps_link);
    }
    ImGui::PopTextWrapPos();

    // The outfits: the range the site opened, as the numbers a driver picks.
    caption(outfits_box, "НАРЯДЫ", outfits_box.min.y + 18.0f * scale);
    y = outfits_box.min.y + 48.0f * scale;
    ImGui::PushTextWrapPos(outfits_box.max.x - pad);
    if (mp_result.ok && !mp_result.no_event && mp_fetched_once) {
        const auto& event = mp_result.event;
        const auto shrink = [](std::string text) {
            if (const auto at = text.find('T'); at != std::string::npos) text[at] = ' ';
            if (text.size() > 3 && text.compare(text.size() - 3, 3, ":00") == 0) text.resize(text.size() - 3);
            return text;
        };
        const auto to_int = [&shrink](const std::string& text) {
            try {
                return std::stoi(shrink(text));
            } catch (...) {
                return -1;
            }
        };
        const int first = to_int(event.outfits_open);
        const int last = to_int(event.outfits_close);
        if (first > 0 && last >= first && last - first < 48) {
            if (auto* heading = ui::heading_font()) ImGui::PushFont(heading);
            ImGui::SetCursorScreenPos({x, y});
            ImGui::TextUnformatted(("Наряды " + std::to_string(first) + " - " + std::to_string(last)).c_str());
            y = ImGui::GetItemRectMax().y + 12.0f * scale;
            if (ui::heading_font()) ImGui::PopFont();
            const auto taken = [&event](const int number) {
                const auto text = std::to_string(number);
                return std::find(event.taken_outfits.begin(), event.taken_outfits.end(), text) != event.taken_outfits.end();
            };
            const float chip = 46.0f * scale;
            const float chip_gap = 8.0f * scale;
            float chip_x = x;
            for (int number = first; number <= last; ++number) {
                if (chip_x + chip > outfits_box.max.x - pad) {
                    chip_x = x;
                    y += chip + chip_gap;
                }
                const Rect box{{chip_x, y}, {chip_x + chip, y + chip}};
                const bool used = taken(number);
                draw->AddRectFilled(box.min, box.max, used ? rgb(64, 46, 46) : rgb(255, 255, 255, 10), 10.0f * scale);
                draw->AddRect(box.min, box.max, used ? rgb(150, 92, 92) : card_line, 10.0f * scale, 0, 1.0f);
                const auto text = std::to_string(number);
                const auto size = label_size(ui::button_font(), 14.0f * scale, text);
                label(draw, ui::button_font(), 14.0f * scale,
                      {box.centre().x - size.x * 0.5f, box.centre().y - size.y * 0.5f}, used ? rgb(200, 150, 150) : grey, text);
                chip_x += chip + chip_gap;
            }
            y += chip + 14.0f * scale;
            ImGui::SetCursorScreenPos({x, y});
            if (event.taken_outfits.empty()) {
                hint("Все наряды свободны: заявку подают на сайте dark-team.ru.");
            } else {
                hint(("Занято: " + std::to_string(event.taken_outfits.size()) + ". Заявку подают на сайте dark-team.ru.").c_str());
            }
        } else if (!event.taken_outfits.empty()) {
            ImGui::SetCursorScreenPos({x, y});
            ImGui::TextUnformatted(("Занято: " + std::to_string(event.taken_outfits.size())).c_str());
            y = ImGui::GetItemRectMax().y + 6.0f * scale;
            std::size_t shown = 0;
            for (const auto& outfit : event.taken_outfits) {
                if (shown++ == 5 || y + 22.0f * scale > outfits_box.max.y - 24.0f * scale) {
                    ImGui::SetCursorScreenPos({x, y});
                    ImGui::TextDisabled("...");
                    break;
                }
                ImGui::SetCursorScreenPos({x, y});
                ImGui::BulletText("%s", outfit.c_str());
                y = ImGui::GetItemRectMax().y + 2.0f * scale;
            }
        } else {
            ImGui::SetCursorScreenPos({x, y});
            hint("Наряды свободны: заявку подают на сайте dark-team.ru.");
        }
    } else {
        ImGui::SetCursorScreenPos({x, y});
        hint("Наряды появятся вместе с расписанием.");
    }
    ImGui::PopTextWrapPos();

    } // mp_tab == 0: event and outfits

    const bool room_blocked = running() || pending_session.has_value() || room_joining || room_creating || host_room_busy();
    const auto small_line = [&](const float sx, float& line_y, const float width, const char* text, const ImU32 colour) {
        if (auto* small = ui::small_font()) ImGui::PushFont(small);
        ImGui::SetCursorScreenPos({sx, line_y});
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(colour));
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
        if (ui::small_font()) ImGui::PopFont();
        (void)width;
        line_y = ImGui::GetItemRectMax().y + 6.0f * scale;
    };

    if (mp_tab == 0) {
        // The shared server: its address, the player's nick from the account
        // and the way in.
        caption(server_box, "ОБЩИЙ СЕРВЕР", server_box.min.y + 18.0f * scale);
        y = server_box.min.y + 48.0f * scale;
        const auto sx = server_box.min.x + pad;
        const auto server_width = server_box.width() - pad * 2.0f;
        if (auto* heading = ui::heading_font()) ImGui::PushFont(heading);
        ImGui::SetCursorScreenPos({sx, y});
        ImGui::TextUnformatted("mp.dark-team.ru");
        y = ImGui::GetItemRectMax().y + 6.0f * scale;
        if (ui::heading_font()) ImGui::PopFont();
        ImGui::SetCursorScreenPos({sx, y});
        ImGui::PushTextWrapPos(sx + server_width);
        hint("Подключение происходит автоматически, если ваша заявка была одобрена организаторами.");
        ImGui::PopTextWrapPos();
        y = ImGui::GetItemRectMax().y + 12.0f * scale;

        caption(server_box, "НИКНЕЙМ", y);
        y += 24.0f * scale;
        const Rect nick_box{{sx, y}, {sx + server_width, y + 40.0f * scale}};
        draw->AddRectFilled(nick_box.min, nick_box.max, rgb(255, 255, 255, 15), 10.0f * scale);
        draw->AddRect(nick_box.min, nick_box.max, card_line, 10.0f * scale);
        const auto shown_nick = account_nick().empty() ? std::string("—") : account_nick();
        label(draw, ui::body_font(), 15.0f * scale, {nick_box.min.x + 12.0f * scale, nick_box.centre().y - 8.0f * scale},
              shown_nick == "—" ? dim : white, shown_nick);
        y = nick_box.max.y + 8.0f * scale;

        const bool can_join_official = vfs != nullptr && nick_fits() && !room_blocked && !account_token.empty();
        const Rect join{{sx, y}, {sx + server_width, y + 46.0f * scale}};
        if (plate("##mp_join", join, "Подключиться", can_join_official, false)) {
            set_text(address, "mp.dark-team.ru");
            begin_network_session();
        }
        y = join.max.y + 8.0f * scale;
        if (!vfs) {
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + server_width);
            warning("Сначала укажите папку сборки в настройках.");
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 4.0f * scale;
        } else if (running()) {
            ImGui::SetCursorScreenPos({sx, y});
            hint("Игра уже запущена: подключение из второго окна недоступно.");
            y = ImGui::GetItemRectMax().y + 4.0f * scale;
        } else if (account_token.empty()) {
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + server_width);
            warning("Войдите в аккаунт dark-team.ru.");
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 8.0f * scale;
            const Rect login{{sx, y}, {sx + server_width, y + 40.0f * scale}};
            if (plate("##mp_login", login, "Войти в аккаунт", true, true)) page = Page::account;
            y = login.max.y + 4.0f * scale;
        }
        if (!net_error.empty()) {
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + server_width);
            warning(net_error.c_str());
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 4.0f * scale;
        }

        // How to get onto the shared server, in the menu's quiet list.
        caption(how_box, "ПЕРЕД ПОЕЗДКОЙ", how_box.min.y + 18.0f * scale);
        y = how_box.min.y + 44.0f * scale;
        auto* how_font = ui::small_font();
        if (how_font) ImGui::PushFont(how_font);
        for (const char* line : {"Подайте заявку на dark-team.ru/multiplayer: наряд закрепят за вашим никнеймом.",
                                 "Никнейм ставится из аккаунта dark-team.ru (до 15 знаков).",
                                 "Вход в аккаунт обязателен: без него сервер не пустит.",
                                 "Маршрут, время и погоду выдаёт сервер при подключении."}) {
            ImGui::SetCursorScreenPos({how_box.min.x + pad, y});
            ImGui::PushTextWrapPos(how_box.max.x - pad);
            ImGui::TextWrapped("• %s", line);
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 4.0f * scale;
        }
        if (how_font) ImGui::PopFont();
    } else {
        // ---- Пользовательские мультиплееры: the relay's list on the left ----
        const auto px = public_box.min.x + pad;
        const auto public_width = public_box.width() - pad * 2.0f;
        caption(public_box, "КОМНАТЫ", public_box.min.y + 18.0f * scale);
        float header_y = public_box.min.y + 44.0f * scale;
        if (auto* heading = ui::heading_font()) ImGui::PushFont(heading);
        ImGui::SetCursorScreenPos({px, header_y});
        ImGui::TextUnformatted("Пользовательские мультиплееры");
        header_y = ImGui::GetItemRectMax().y + 4.0f * scale;
        if (ui::heading_font()) ImGui::PopFont();
        float list_y = header_y + 8.0f * scale;
        ImGui::SetCursorScreenPos({px, list_y});
        ImGui::PushTextWrapPos(px + public_width * 0.72f);
        hint("Комнаты, которые открыли игроки. Хост — компьютер одного из игроков; вход по нажатию на комнату или по коду справа.");
        ImGui::PopTextWrapPos();
        list_y = ImGui::GetItemRectMax().y + 14.0f * scale;

        const Rect list_box{{px, list_y}, {public_box.max.x - pad, public_box.max.y - pad}};
        draw->AddRectFilled(list_box.min, list_box.max, rgb(255, 255, 255, 6), 12.0f * scale);
        draw->AddRect(list_box.min, list_box.max, card_line, 12.0f * scale, 0, 1.0f);
        const float row_h = 60.0f * scale;
        if (account_token.empty()) {
            ImGui::SetCursorScreenPos({list_box.min.x + 22.0f * scale, list_box.min.y + 22.0f * scale});
            warning("Войдите в аккаунт dark-team.ru, чтобы видеть комнаты и входить в них.");
            const Rect login{{list_box.min.x + 22.0f * scale, list_box.min.y + 62.0f * scale},
                             {list_box.min.x + 22.0f * scale + quiet_width("Войти в аккаунт"), list_box.min.y + 100.0f * scale}};
            if (plate("##rooms_login", login, "Войти в аккаунт", true, true)) page = Page::account;
        } else if (!rooms_fetched_once && !rooms_error.empty()) {
            ImGui::SetCursorScreenPos({list_box.min.x + 22.0f * scale, list_box.min.y + 22.0f * scale});
            ImGui::PushTextWrapPos(list_box.max.x - 22.0f * scale);
            warning(rooms_error.c_str());
            ImGui::PopTextWrapPos();
            if (rooms_result.status == 401 || rooms_result.status == 503) {
                const Rect login{{list_box.min.x + 22.0f * scale, list_box.min.y + 62.0f * scale},
                                 {list_box.min.x + 22.0f * scale + quiet_width("Войти в аккаунт"), list_box.min.y + 100.0f * scale}};
                if (plate("##rooms_login_error", login, "Войти в аккаунт", true, true)) page = Page::account;
            }
        } else if (!rooms_fetched_once) {
            ImGui::SetCursorScreenPos({list_box.min.x + 22.0f * scale, list_box.min.y + 22.0f * scale});
            hint("Загружаю комнаты...");
        } else if (rooms_result.rooms.empty()) {
            ImGui::SetCursorScreenPos({list_box.min.x + 22.0f * scale, list_box.min.y + 22.0f * scale});
            hint("Сейчас пользовательских мультиплееров нет. Создайте свой справа — он появится здесь.");
        } else {
            const int fit_rows = (std::max)(1, static_cast<int>((list_box.height() - 12.0f * scale) / row_h));
            int shown = 0;
            float row_y = list_box.min.y + 6.0f * scale;
            for (const auto& room : rooms_result.rooms) {
                if (shown >= fit_rows) break;
                const Rect row{{list_box.min.x + 6.0f * scale, row_y},
                               {list_box.max.x - 6.0f * scale, row_y + row_h - 6.0f * scale}};
                ImGui::SetCursorScreenPos(row.min);
                ImGui::PushID(room.id.c_str());
                const bool clicked = ImGui::InvisibleButton("##room_row", {row.width(), row.height()});
                const bool hovered = ImGui::IsItemHovered();
                ImGui::PopID();
                if (hovered) {
                    draw->AddRectFilled(row.min, row.max, rgb(255, 255, 255, 16), 8.0f * scale);
                    draw->AddRect(row.min, row.max, card_line_hover, 8.0f * scale, 0, 1.0f);
                }
                const auto title = room.title.empty() ? room.id : room.title;
                const auto measured = label_size(ui::body_font(), 16.0f * scale, title);
                (void)measured;
                draw->PushClipRect(row.min, {row.max.x - 136.0f * scale, row.max.y}, true);
                label(draw, ui::body_font(), 16.0f * scale, {row.min.x + 16.0f * scale, row.min.y + 8.0f * scale},
                      hovered ? white : rgb(235, 238, 244), title);
                std::string meta = "Хост: " + room.host + "  ·  Маршрут: " + room.route + "  ·  " +
                                   std::to_string(room.players + 1) + "/" + std::to_string(room.maxPlayers + 1);
                label(draw, ui::small_font(), 12.0f * scale, {row.min.x + 16.0f * scale, row.min.y + 32.0f * scale}, dim, meta);
                draw->PopClipRect();
                const Rect go{{row.max.x - 112.0f * scale, row.centre().y - 15.0f * scale},
                              {row.max.x - 12.0f * scale, row.centre().y + 15.0f * scale}};
                draw->AddRectFilled(go.min, go.max, hovered ? rgb(255, 255, 255) : rgb(255, 255, 255, 16), 8.0f * scale);
                const auto go_size = label_size(ui::button_font(), 13.0f * scale, "Войти");
                label(draw, ui::button_font(), 13.0f * scale, {go.centre().x - go_size.x * 0.5f, go.centre().y - go_size.y * 0.5f},
                      hovered ? rgb(19, 21, 25) : white, "Войти");
                if (clicked && !room_blocked && !account_token.empty()) start_join_room(room.id);
                row_y += row_h;
                ++shown;
            }
            if (rooms_result.rooms.size() > static_cast<std::size_t>(shown)) {
                const std::string more = "И ещё " + std::to_string(rooms_result.rooms.size() - static_cast<std::size_t>(shown)) +
                                         " — обновите список позже.";
                if (auto* small = ui::small_font()) ImGui::PushFont(small);
                ImGui::SetCursorScreenPos({list_box.min.x + 16.0f * scale, list_box.max.y - 22.0f * scale});
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.44f, 0.46f, 0.50f, 1.0f});
                ImGui::TextUnformatted(more.c_str());
                ImGui::PopStyleColor();
                if (ui::small_font()) ImGui::PopFont();
            }
        }

        // ---- The side card: join by code, create a room, or the lobby ----
        const auto sx = side_box.min.x + pad;
        const auto panel_width = side_box.width() - pad * 2.0f;
        y = side_box.min.y + 18.0f * scale;
        if (host_room.preparing || host_room.ready || host_room.active) {
            caption(side_box, "СВОЯ КОМНАТА", y);
            y += 30.0f * scale;
            if (auto* heading = ui::heading_font()) ImGui::PushFont(heading);
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::Text("Комната %s", host_room.roomId.c_str());
            y = ImGui::GetItemRectMax().y + 6.0f * scale;
            if (ui::heading_font()) ImGui::PopFont();
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + panel_width);
            if (host_room.preparing) {
                hint("Запускаю сервер комнаты на этом компьютере...");
            } else if (host_room.active) {
                hint("Игра идёт на этом компьютере. Закройте комнату после игры.");
            } else {
                hint(host_room.is_public ? "Комната видна в списке публичных комнат; вход также по коду."
                                         : "Комната приватная: её нет в списке, вход только по коду.");
            }
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 14.0f * scale;
            if (host_room.ready || host_room.active) {
                const std::string counts = "В комнате: " + std::to_string(host_room.players + 1) + " из " +
                                           std::to_string(host_room.maxPlayers + 1) + " (хост и гости).";
                ImGui::SetCursorScreenPos({sx, y});
                hint(counts.c_str());
                y = ImGui::GetItemRectMax().y + 16.0f * scale;
                const float half = (panel_width - 10.0f * scale) * 0.5f;
                const Rect play_btn{{sx, y}, {sx + half, y + 44.0f * scale}};
                const Rect close_btn{{sx + half + 10.0f * scale, y}, {sx + panel_width, y + 44.0f * scale}};
                if (plate("##room_play", play_btn, "Войти в игру", host_room.ready && !host_room.active && !running() && !pending_session, false))
                    begin_host_game();
                if (plate("##room_close", close_btn, "Закрыть комнату", true, true)) close_host_room(true);
                y = play_btn.max.y + 12.0f * scale;
            }
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + panel_width);
            hint("Сервер комнаты работает на этом компьютере; игровой трафик идёт через наш релей. Пока комната открыта, меню шлёт heartbeat.");
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 8.0f * scale;
        } else {
            caption(side_box, "ВОЙТИ ПО КОДУ", y);
            y += 28.0f * scale;
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + panel_width);
            hint("Код комнаты — 8 знаков. Приватная комната доступна только по нему.");
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 10.0f * scale;

            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {10.0f * scale, 8.0f * scale});
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{1.0f, 1.0f, 1.0f, 0.06f});
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4{1.0f, 1.0f, 1.0f, 0.10f});
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4{1.0f, 1.0f, 1.0f, 0.12f});
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{1.0f, 1.0f, 1.0f, 0.14f});
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            const float join_width = 106.0f * scale;
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::SetNextItemWidth(panel_width - join_width - 8.0f * scale);
            if (auto* body = ui::body_font()) ImGui::PushFont(body);
            const bool enter_pressed = ImGui::InputTextWithHint("##room_code", "8 знаков, например 7K2M9Q4A", room_code.data(),
                                                                 room_code.size(), ImGuiInputTextFlags_CharsUppercase);
            if (auto* body = ui::body_font()) ImGui::PopFont();
            const float input_bottom = ImGui::GetItemRectMax().y;
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(4);
            const bool can_join_code = !room_blocked && !account_token.empty() && room_code[0] != '\0';
            const float field_height = input_bottom - y;
            const Rect code_btn{{sx + panel_width - join_width, y}, {sx + panel_width, input_bottom}};
            const bool join_clicked = plate("##room_join_btn", code_btn, "Войти", can_join_code, false);
            ImGui::PopStyleVar(2);
            if ((join_clicked || (enter_pressed && can_join_code)) && can_join_code) start_join_room(room_code.data());
            y = (std::max)(input_bottom, code_btn.max.y) + 14.0f * scale;
            (void)field_height;

            draw->AddLine({sx, y}, {sx + panel_width, y}, card_line, 1.0f);
            y += 14.0f * scale;

            caption(side_box, "СОЗДАТЬ КОМНАТУ", y);
            y += 28.0f * scale;
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + panel_width);
            hint("Комната на этом компьютере: сервер поднимется здесь, гости зайдут через релей.");
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 10.0f * scale;

            if (room_route < 0 && route >= 0) room_route = route;
            if (room_route >= static_cast<int>(routes.size())) room_route = -1;
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f * scale);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8.0f * scale, 6.0f * scale});
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{1.0f, 1.0f, 1.0f, 0.06f});
            ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4{1.0f, 1.0f, 1.0f, 0.10f});
            ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4{1.0f, 1.0f, 1.0f, 0.12f});
            const char* visibility_items[] = {"Приватная", "Публичная"};
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::SetNextItemWidth(132.0f * scale);
            menu_combo("##room_visibility", &room_visibility, visibility_items, 2);
            ImGui::SameLine(0.0f, 8.0f * scale);
            const std::string route_preview = room_route >= 0 && room_route < static_cast<int>(routes.size())
                                                  ? (room_route < static_cast<int>(route_names.size()) &&
                                                             !route_names[static_cast<std::size_t>(room_route)].empty()
                                                         ? route_names[static_cast<std::size_t>(room_route)]
                                                         : routes[static_cast<std::size_t>(room_route)])
                                                  : std::string("Маршрут не выбран");
            ImGui::SetNextItemWidth(panel_width - 132.0f * scale - 8.0f * scale);
            if (begin_menu_combo("##room_route", route_preview.c_str())) {
                for (int i = 0; i < static_cast<int>(routes.size()); ++i) {
                    const std::string shown = i < static_cast<int>(route_names.size()) &&
                                                      !route_names[static_cast<std::size_t>(i)].empty()
                                                  ? route_names[static_cast<std::size_t>(i)]
                                                  : routes[static_cast<std::size_t>(i)];
                    if (ImGui::Selectable(shown.c_str(), i == room_route)) room_route = i;
                }
                ImGui::EndCombo();
            }
            const float combo_bottom = ImGui::GetItemRectMax().y;
            ImGui::PopStyleColor(3);
            ImGui::PopStyleVar(2);
            y = combo_bottom + 10.0f * scale;
            // The room's clock, season, weather and places (the host makes one
            // of them): the server starts with them, the relay takes the guests.
            {
                const float label_width = 132.0f * scale;
                ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f * scale);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8.0f * scale, 6.0f * scale});
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{1.0f, 1.0f, 1.0f, 0.06f});
                ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4{1.0f, 1.0f, 1.0f, 0.10f});
                ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4{1.0f, 1.0f, 1.0f, 0.12f});
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{1.0f, 1.0f, 1.0f, 0.14f});
                const auto row = [&](const char* label) {
                    ImGui::SetCursorScreenPos({sx, y});
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(label);
                    ImGui::SetCursorScreenPos({sx + label_width, y});
                    ImGui::SetNextItemWidth(panel_width - label_width);
                };
                char time_text[32];
                std::snprintf(time_text, sizeof time_text, "Время %02d:%02d", room_minutes / 60, room_minutes % 60);
                row(time_text);
                ImGui::SliderInt("##room_time", &room_minutes, 0, 24 * 60 - 1, " ");
                y = ImGui::GetItemRectMax().y + 6.0f * scale;
                const char* seasons[4];
                for (int i = 0; i < 4; ++i) seasons[i] = tr(season_names[i]);
                row("Сезон");
                menu_combo("##room_season", &room_season, seasons, 4);
                y = ImGui::GetItemRectMax().y + 6.0f * scale;
                const char* weathers[4];
                for (int i = 0; i < 4; ++i) weathers[i] = tr(weather_names[i]);
                row("Погода");
                menu_combo("##room_weather", &room_weather, weathers, 4);
                y = ImGui::GetItemRectMax().y + 6.0f * scale;
                {
                    ImGui::SetCursorScreenPos({sx + label_width, y});
                    const std::string dynamic_label = std::string(tr("Dynamic weather")) + "##room_dynamic_weather";
                    ImGui::Checkbox(dynamic_label.c_str(), &room_dynamic_weather);
                    y = ImGui::GetItemRectMax().y + 6.0f * scale;
                }
                row("Игроков (2–10)");
                ImGui::SliderInt("##room_players", &room_players, 2, 10, "%d");
                y = ImGui::GetItemRectMax().y + 10.0f * scale;
                ImGui::PopStyleColor(4);
                ImGui::PopStyleVar(2);
            }
            const Rect create_btn{{sx, y}, {sx + panel_width, y + 44.0f * scale}};
            if (plate("##room_create", create_btn, room_creating ? "Создаю комнату..." : "Создать комнату",
                      !room_blocked && !account_token.empty() && room_route >= 0, false))
                start_host_room();
            y = create_btn.max.y + 12.0f * scale;

            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + panel_width);
            hint("Публичная комната появится в списке слева. Приватную видно только по коду — передайте его друзьям.");
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 8.0f * scale;
        }
    }

    if (mp_tab == 1) {
        const auto sx = side_box.min.x + pad;
        const auto w = side_box.width() - pad * 2.0f;
        if (!room_status.empty()) {
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + w);
            hint(room_status.c_str());
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 8.0f * scale;
        }
        if (!room_error.empty()) {
            ImGui::SetCursorScreenPos({sx, y});
            ImGui::PushTextWrapPos(sx + w);
            warning(room_error.c_str());
            ImGui::PopTextWrapPos();
            y = ImGui::GetItemRectMax().y + 8.0f * scale;
            if (room_error_status == 401 || room_error_status == 503) {
                const Rect login{{sx, y}, {sx + quiet_width("Войти в аккаунт"), y + 38.0f * scale}};
                if (plate("##room_login_error", login, "Войти в аккаунт", true, true)) page = Page::account;
            }
        }
    }

    // The call to action under the cards: the application lives on the site.
    if (mp_tab == 0 && h3 > 40.0f * scale) {
        ImGui::SetCursorScreenPos({cta_box.min.x + pad, cta_box.centre().y - 10.0f * scale});
        ImGui::TextUnformatted("Заявка подаётся на сайте dark-team.ru, подключение — с этой страницы.");
        const Rect apply{{cta_box.max.x - pad - 250.0f * scale, cta_box.centre().y - 23.0f * scale},
                         {cta_box.max.x - pad, cta_box.centre().y + 23.0f * scale}};
        if (plate("##mp_apply", apply, "Подать заявку на сайте", true, false)) open_link("https://dark-team.ru/multiplayer");
    }
}

// The tabs. Their items close at once; the chosen tab is drawn below them.
void Launcher::State::draw_tabs() {    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {20.0f, 8.0f});
    auto* large = viewer::large_font();
    if (large) ImGui::PushFont(large);
    // A tab chosen in code shows on the next frame; till then the bar's
    // own choice does not count.
    const bool forcing = select_tab;
    select_tab = false;
    if (ImGui::BeginTabBar("##tabs", ImGuiTabBarFlags_NoTooltip)) {
        const std::string labels[] = {std::string(tr("Single player")) + "###single", std::string(tr("Network game")) + "###network",
                                      std::string(tr("Settings")) + "###settings", std::string(tr("Graphics")) + "###graphics",
                                      std::string(tr("Information")) + "###info"};
        for (int i = 0; i < tab_count; ++i) {
            const auto which = static_cast<Tab>(i);
            const ImGuiTabItemFlags flags = forcing && tab == which ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if (!ImGui::BeginTabItem(labels[i].c_str(), nullptr, flags)) continue;
            ImGui::EndTabItem();
            if (!forcing && tab != which) {
                tab = which;
                remember("launcher_tab", tab_keys[i]);
            }
        }
        ImGui::EndTabBar();
    }
    if (large) ImGui::PopFont();
    ImGui::PopStyleVar();
}

namespace {

// A list's line to choose, a long text going on below (a route's folder, which
// tells it from another of its name, stands last). True: pressed.
bool wrapped_line(const std::string& text, const bool chosen) {
    const auto at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool pressed = ImGui::Selectable("##line", chosen, 0, {0.0f, ImGui::CalcTextSize(text.c_str(), nullptr, false, width).y});
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), at, ImGui::GetColorU32(ImGuiCol_Text), text.c_str(), nullptr, width);
    return pressed;
}

} // namespace

// Single player: route, consist (with its search) and path on the left, the
// trip on the right.
void Launcher::State::draw_single(const float height) {
    if (!vfs) {
        if (ImGui::BeginChild("##single_empty", {0.0f, height}, panel_flags)) {
            ImGui::TextWrapped("%s", tr("The routes and locomotives are read from the RTS folder: give it in Settings."));
            ImGui::Spacing();
            if (ImGui::Button(tr("Go to Settings"))) {
                tab = Tab::settings;
                select_tab = true;
            }
        }
        ImGui::EndChild();
        return;
    }
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    ImGui::PushFont(ui::body_font());
    const float options_width = std::clamp(ImGui::GetIO().DisplaySize.x * 0.36f, 430.0f, 540.0f);
    const float lists_width = ImGui::GetContentRegionAvail().x - options_width - spacing;

    if (ImGui::BeginChild("##lists", {lists_width, height}, panel_flags)) {
        constexpr auto table_flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame;
        const ImVec2 lists_avail = ImGui::GetContentRegionAvail();
        const float table_height = lists_avail.y;
        // The list boxes are windows of their own: -FLT_MIN would let them
        // grow past the table.
        const float list_height = (std::max)(80.0f, table_height - 48.0f);
        if (ImGui::BeginTable("##choice", 3, table_flags, {lists_avail.x, table_height})) {
            const auto route_header = std::string(tr("Route")) + "  " + std::to_string(routes.size()) + "###route";
            const auto consist_header = std::string(tr("Locomotive")) + "  " + std::to_string(consists.size()) + "###consist";
            const auto path_header = std::string(tr("Train path")) + "  " + std::to_string(paths.size()) + "###path";
            ImGui::TableSetupColumn(route_header.c_str());
            ImGui::TableSetupColumn(consist_header.c_str());
            ImGui::TableSetupColumn(path_header.c_str());
            ImGui::TableHeadersRow();
            ImGui::TableNextRow();

            ImGui::TableNextColumn();
            if (ImGui::BeginListBox("##routes", {-FLT_MIN, list_height})) {
                for (std::size_t i = 0; i < routes.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    if (wrapped_line(route_names[i], route == static_cast<int>(i)) && route != static_cast<int>(i)) {
                        route = static_cast<int>(i);
                        load_paths();
                    }
                    ImGui::PopID();
                }
                ImGui::EndListBox();
            }

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!consist_used());
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##filter", tr("search"), filter.data(), filter.size());
            const auto wanted = viewer::search_form(filter.data());
            const float search_height = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
            if (ImGui::BeginListBox("##consists", {-FLT_MIN, (std::max)(60.0f, list_height - search_height)})) {
                // The route's own under a heading of theirs, the game's after.
                int heading = 0;
                for (std::size_t i = 0; i < consists.size(); ++i) {
                    if (!wanted.empty() && i < consist_search.size() && consist_search[i].find(wanted) == std::string::npos) continue;
                    if (const int part = i < own_consists ? 1 : 2; own_consists > 0 && part != heading) {
                        ImGui::SeparatorText(part == 1 ? tr("Of this route") : tr("Of the game"));
                        heading = part;
                    }
                    if (ImGui::Selectable(consists[i].c_str(), consist == static_cast<int>(i))) consist = static_cast<int>(i);
                }
                ImGui::EndListBox();
            }

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!consist_used());
            if (ImGui::BeginListBox("##paths", {-FLT_MIN, list_height})) {
                if (ImGui::Selectable(tr("(the route's first path)"), path < 0)) path = -1;
                for (std::size_t i = 0; i < paths.size(); ++i) {
                    const auto& p = paths[i];
                    const auto label = (p.name.empty() ? p.file : p.name) + "##" + p.file;
                    if (ImGui::Selectable(label.c_str(), path == static_cast<int>(i))) path = static_cast<int>(i);
                    if (ImGui::IsItemHovered() && !p.start.empty()) ImGui::SetTooltip("%s -> %s (%s)", p.start.c_str(), p.end.c_str(), p.file.c_str());
                }
                ImGui::EndListBox();
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();

    if (ImGui::BeginChild("##trip_panel", {options_width, height}, panel_flags)) {
        const float label_width = std::clamp(options_width * 0.48f, 190.0f, 240.0f);
        section_title(tr("Trip"));
        const auto* scenario = chosen_activity();
        if (begin_form("##saved_game_form", label_width)) {
            // A saved game (as RTS's Load): it sets everything below.
            form_row(tr("Saved game"));
            const auto fresh = std::string(tr("(a new game)"));
            const auto& shown = save >= 0 && save < static_cast<int>(saves.size()) ? saves[static_cast<std::size_t>(save)] : fresh;
            ImGui::BeginDisabled(saves.empty());
            if (begin_menu_combo("##saved_game", shown.c_str())) {
                if (ImGui::Selectable(fresh.c_str(), save < 0)) save = -1;
                for (int i = 0; i < static_cast<int>(saves.size()); ++i)
                    if (ImGui::Selectable(saves[static_cast<std::size_t>(i)].c_str(), save == i)) save = i;
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::EndTable();
        }
        if (save >= 0) hint(tr("The saved game sets the scenario, the trains, the time and the weather: the choices below wait."));
        ImGui::BeginDisabled(save >= 0);
        if (begin_form("##scenario_form", label_width)) {
            // The route's RTS scenarios (RTS_ACT): one sets everything below.
            form_row(tr("Scenario"));
            const auto none = std::string(tr("none"));
            const auto shown = scenario ? (scenario->activity.name.empty() ? scenario->file : scenario->activity.name) : none;
            ImGui::BeginDisabled(activities.empty());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (begin_menu_combo("##activity", shown.c_str())) {
                if (ImGui::Selectable(none.c_str(), activity < 0)) activity = -1;
                for (int i = 0; i < static_cast<int>(activities.size()); ++i) {
                    const auto& file = activities[static_cast<std::size_t>(i)];
                    const auto label = (file.activity.name.empty() ? file.file : file.activity.name) + "##" + file.file;
                    if (ImGui::Selectable(label.c_str(), activity == i)) activity = i;
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::EndTable();
        }
        if (scenario) {
            const auto& a = scenario->activity;
            const auto clock = [](const std::int32_t seconds) {
                char text[16];
                std::snprintf(text, sizeof text, "%02d:%02d", seconds / 3600 % 24, seconds / 60 % 60);
                return std::string(text);
            };
            if (!a.starts_in.empty() || !a.ends_in.empty()) hint(trf("From %s to %s", a.starts_in.c_str(), a.ends_in.c_str()).c_str());
            hint(trf("Starts at %s, lasts %s; %s, %s", clock(a.start_time).c_str(), clock(a.duration).c_str(),
                     tr(season_names[std::clamp(a.season, 0, 3)]), tr(weather_names[std::clamp(a.weather, 0, 2)]))
                     .c_str());
            if (!a.description.empty()) hint(a.description.c_str());
            std::size_t traffic = 0;
            for (const auto& service : a.services)
                if (service.type == formats::ActivityServiceType::traffic) traffic += service.trains.size();
            hint(trf("The scenario's events run: its messages (F11), its reports (F8), signals, sounds; its %zu traffic trains come "
                     "out at their times and run as RTS's traffic (block points, the end of their paths).",
                     traffic)
                     .c_str());
        } else if (activities.empty() && route >= 0) {
            hint(tr("The route has no scenarios (RTS_ACT)."));
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(scenario != nullptr);
        if (begin_form("##trip", label_width)) {
            char time[16];
            std::snprintf(time, sizeof time, "%02d:%02d", minutes / 60, minutes % 60);
            form_row(tr("Time"));
            ImGui::SliderInt("##time", &minutes, 0, 24 * 60 - 1, time);
            const char* seasons[4];
            for (int i = 0; i < 4; ++i) seasons[i] = tr(season_names[i]);
            form_row(tr("Season"));
            menu_combo("##season", &season, seasons, 4);
            const char* weathers[4];
            for (int i = 0; i < 4; ++i) weathers[i] = tr(weather_names[i]);
            form_row(tr("Weather"));
            menu_combo("##weather", &weather, weathers, 4);
            const char* starts[3];
            for (int i = 0; i < 3; ++i) starts[i] = tr(start_names[i]);
            form_row(tr("Train start"));
            menu_combo("##start", &start, starts, 3);
            form_row(tr("Chocks"));
            ImGui::Checkbox(tr("at the front and rear##chocks"), &chocks);
            if (chocks) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                hint(tr("Put under the train at the start when its consist has none of its own; taken off with the car menu's \"Remove drag\"."));
            }
            const char* spawns[4];
            for (int i = 0; i < 4; ++i) spawns[i] = tr(spawn_names[i]);
            form_row(tr("Start at"));
            menu_combo("##spawn", &spawn, spawns, 4);
            form_row(tr("Situation"));
            const auto none = std::string(tr("none"));
            const auto& shown = situation >= 0 ? situations[static_cast<std::size_t>(situation)] : none;
            ImGui::BeginDisabled(situations.empty());
            if (begin_menu_combo("##situation", shown.c_str())) {
                if (ImGui::Selectable(none.c_str(), situation < 0)) situation = -1;
                for (int i = 0; i < static_cast<int>(situations.size()); ++i) {
                    if (ImGui::Selectable(situations[static_cast<std::size_t>(i)].c_str(), situation == i)) situation = i;
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::EndTable();
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
        if (!scenario) {
            // A scenario sets all of it.
            if (spawn == beside_the_car) hint(tr("On foot next to the cab car, as RTS starts an activity."));
            if (spawn == no_train) hint(tr("A flight over the route; the first consist put on the track in Track control (Ctrl+Alt+F7) is yours."));
            if (situation >= 0) {
                hint(tr("The situation's trains replace the consist chosen here."));
            } else if (situations.empty()) {
                hint(tr("Situations are saved in the game: Train window, Situations."));
            }
        }
        ImGui::EndDisabled(); // the choices a saved game sets
    }
    ImGui::EndChild();
    ImGui::PopFont();
}

// Network play: joining a server on the left; an own server on the right,
// its place kept for when there is one.
void Launcher::State::draw_network(const float height) {
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float host_width = std::clamp(ImGui::GetIO().DisplaySize.x * 0.36f, 430.0f, 540.0f);
    const float join_width = ImGui::GetContentRegionAvail().x - host_width - spacing;

    if (ImGui::BeginChild("##join", {join_width, height}, panel_flags)) {
        const float label_width = std::clamp(join_width * 0.30f, 170.0f, 240.0f);
        section_title(tr("Join a server"));
        if (begin_form("##join_form", label_width)) {
            form_row(tr("Server address"));
            ImGui::InputTextWithHint("##address", "127.0.0.1:800", address.data(), address.size());
            form_row(tr("Nick"));
            ImGui::InputText("##nick", nick.data(), nick.size());
            if (console_role_shown) {
                const char* roles[2];
                for (int i = 0; i < 2; ++i) roles[i] = tr(net_role_names[i]);
                form_row(tr("Join as"));
                menu_combo("##net_role", &net_role, roles, 2);
            }
            ImGui::EndTable();
        }
        if (net_role == net_role_dispatcher) {
            hint(tr("The dispatcher's console of an openRTS server: the route's map and the console's window (trains, players, routes, signals, time). "
                    "The server lets in a console from its own computer with any nick, from elsewhere the nicks given to it with --dispatcher."));
        } else {
            hint(tr("When the dispatcher assigns your train, you sit at its desk."));
        }
        hint(tr("The port is 800 when none is given. The nick is how the other players and the dispatcher see you."));
        const auto length = characters(nick_text());
        if (length == 0) {
            warning(tr("Give a nick: 1 to 15 characters."));
        } else if (length > nick_limit) {
            warning(trf("The nick has %zu characters: RTS takes 15 at most.", length).c_str());
        }
        if (!vfs) warning(tr("Give the RTS folder in Settings: the server's route is opened from it."));
        ImGui::Spacing();
        section_title(tr("Servers joined before"));
        if (servers.empty()) {
            disabled_note(tr("none yet"));
        } else {
            const auto rows = static_cast<float>((std::min)(servers.size(), servers_kept));
            const float box = rows * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().FramePadding.y * 2.0f;
            if (ImGui::BeginListBox("##servers", {-FLT_MIN, box})) {
                const auto current = address_text();
                for (const auto& server : servers) {
                    if (ImGui::Selectable(server.c_str(), server == current)) set_text(address, server);
                }
                ImGui::EndListBox();
            }
        }
        ImGui::Spacing();
        section_title(tr("In the game"));
        hint(tr("The server gives the route, the season, the weather and the time. Your train is assigned by the dispatcher on the console; until then the game waits, and this menu says so."));
        hint(tr("An RTS server (rts_server.exe) takes openRTS and RTS (rts1.exe) players together."));
    }
    ImGui::EndChild();
    ImGui::SameLine();

    if (ImGui::BeginChild("##host", {host_width, height}, panel_flags)) {
        const float label_width = std::clamp(host_width * 0.40f, 150.0f, 210.0f);
        section_title(tr("Own server"));
        hint(tr("Not there yet: an openRTS server is the next stage. For now start an RTS server (rts_server.exe) and join it."));
        ImGui::Spacing();
        ImGui::BeginDisabled(true);
        if (begin_form("##host_form", label_width)) {
            form_row(tr("Port"));
            ImGui::InputInt("##host_port", &host_port, 0, 0);
            form_row(tr("Players"));
            const char* kinds[] = {tr("RTS and openRTS (Legacy)"), tr("openRTS only")};
            menu_combo("##host_players", &host_players, kinds, 2);
            ImGui::EndTable();
        }
        hint(host_players == 0 ? tr("Legacy: rts1.exe joins too; the simulation follows RTS for everyone.")
                               : tr("openRTS only: its own protocol, and the server's simulation settings."));
        ImGui::Spacing();
        ImGui::Button(tr("Start the server"), {-FLT_MIN, 0.0f});
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
}

// Settings: the game (RTS folder, language, keys) and the sound on the left,
// the graphics on the right.
void Launcher::State::draw_settings(const float height) {
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float half = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
    const float label_width = std::clamp(half * 0.38f, 170.0f, 260.0f);

    if (ImGui::BeginChild("##settings_game", {half, height}, panel_flags)) {
        section_title(tr("Game"));
        if (begin_form("##game_form", label_width)) {
            form_row(tr("Build folder"));
            const char* read = tr("Read");
            const char* browse = tr("Browse...");
            const char* registry = tr("From the registry");
            const float pad = ImGui::GetStyle().FramePadding.x * 2.0f + 24.0f;
            const float read_width = ImGui::CalcTextSize(read).x + pad;
            const float browse_width = ImGui::CalcTextSize(browse).x + pad;
            const float registry_width = ImGui::CalcTextSize(registry).x + pad;
            // A narrow column (a small window): the buttons under the field,
            // not cut off at its edge (testers 2026-11-30).
            const float buttons = read_width + browse_width + registry_width + spacing * 3.0f;
            const bool narrow = ImGui::GetContentRegionAvail().x < buttons + 160.0f;
            ImGui::SetNextItemWidth(narrow ? -FLT_MIN : -buttons);
            const bool entered = ImGui::InputText("##root", root_text.data(), root_text.size(), ImGuiInputTextFlags_EnterReturnsTrue);
            if (!narrow) ImGui::SameLine();
            // The next button on this line when it fits, else on the next.
            const auto beside = [&](const float width) {
                const float right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                if (ImGui::GetItemRectMax().x + spacing + width <= right) ImGui::SameLine();
            };
            bool chosen = false;
            if (ImGui::Button(browse, {browse_width, 0.0f})) {
                // The system's folder picker, from the folder given (or the one above it).
                fs::path from = from_utf8(std::string(root_text.data()));
                std::error_code error;
                if (!from.empty() && !fs::is_directory(from, error)) from = from.parent_path();
                if (const auto folder = viewer::open_folder_dialog(from, from_utf8(tr("Choose the build folder (the one with ROUTES and TRAINS)")).wstring())) {
                    set_root(*folder);
                    chosen = true;
                }
            }
            beside(registry_width);
            if (ImGui::Button(registry, {registry_width, 0.0f})) {
                // RTS's own key (MSTS's before it): where the installers put it.
                const auto folder = core::registered_installation();
                registry_missing = !folder;
                if (folder) {
                    set_root(*folder);
                    chosen = true;
                }
            }
            beside(read_width);
            if (ImGui::Button(read, {read_width, 0.0f}) || entered || chosen) {
                set_root(from_utf8(std::string(root_text.data())));
                scan();
                if (is_installation(root)) {
                    remember("root", utf8(root));
                    registry_missing = false;
                }
            }
            int language = viewer::ui_language() == viewer::UiLanguage::russian ? 0 : 1;
            const char* languages[] = {"Русский", "English"};
            form_row("Язык / Language");
            if (menu_combo("##language", &language, languages, 2)) {
                viewer::set_ui_language(language == 0 ? viewer::UiLanguage::russian : viewer::UiLanguage::english);
                remember("language", language == 0 ? "ru" : "en");
            }
            int layout = viewer::key_layout() == viewer::KeyLayout::rts ? 0 : 1;
            const char* layouts[] = {tr("RTS (Num0 / Num1)"), tr("openRTS (no numeric keypad)")};
            form_row(tr("Keys"));
            if (menu_combo("##keys", &layout, layouts, 2)) {
                viewer::set_key_layout(layout == 0 ? viewer::KeyLayout::rts : viewer::KeyLayout::openrts);
                remember("key_layout", layout == 0 ? "rts" : "openrts");
            }
            form_row(tr("Key hints at the bottom of the screen"));
            bool hints = viewer::key_hints();
            if (ImGui::Checkbox("##key_hints", &hints)) {
                viewer::set_key_hints(hints);
                remember("key_hints", hints ? "1" : "0");
            }
            form_row(tr("Mouse sensitivity"));
            float sensitivity = viewer::mouse_sensitivity();
            ImGui::SetNextItemWidth(220.0f);
            if (viewer::slider_with_input("##mouse_sensitivity", &sensitivity, viewer::min_mouse_sensitivity, viewer::max_mouse_sensitivity, "%.2f", "%.2f")) {
                viewer::set_mouse_sensitivity(sensitivity);
                remember("mouse_sensitivity", std::to_string(viewer::mouse_sensitivity()));
            }
            form_row(tr("Head motion in the cab"));
            float head = viewer::head_motion();
            ImGui::SetNextItemWidth(220.0f);
            if (viewer::slider_with_input("##head_motion", &head, 0.0f, viewer::max_head_motion, "%.2f", "%.2f")) {
                viewer::set_head_motion(head);
                remember("head_motion", std::to_string(viewer::head_motion()));
            }
            disabled_note(tr("(the head nods with speeding up, braking and rail joints and leans in curves; 0: as RTS, the cab only sways)"));
            ImGui::EndTable();
        }
        if (vfs) {
            hint(trf("Found: %zu routes, %zu consists.", routes.size(), consists.size()).c_str());
        } else {
            warning(tr("There is no ROUTES folder here: give the build folder."));
        }
        if (registry_missing) warning(tr("Windows's registry names no RTS folder with ROUTES (Microsoft Games\\Train Simulator\\1.0, Path)."));
    }
    ImGui::EndChild();
    ImGui::SameLine();

    if (ImGui::BeginChild("##settings_files", {0.0f, height}, panel_flags)) {
#ifdef _WIN32
        // The settings and the game's log (openrts.log, for a bug report).
        section_title(tr("Settings and log"));
        if (ImGui::Button(tr("Open the settings and log folder"), {-FLT_MIN, 0.0f}))
            ShellExecuteW(nullptr, L"open", viewer::user_data_directory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        hint(utf8(viewer::user_data_directory()).c_str());
        // The game sets MVer at its start where its rights let it; without
        // them, here, with the ones Windows asks for.
        if (!mver) mver = core::registry_mver();
        if (*mver == false) {
            warning(tr("RTS's registry key has no MVer = 1: without it traction motors trip on some trains."));
            if (ImGui::Button(tr("Set MVer = 1 (Windows asks for an administrator's rights)"))) {
                set_mver_elevated();
                mver = core::registry_mver();
                mver_failed = *mver != true;
            }
            if (mver_failed) warning(tr("MVer was not set (the rights not given?)."));
        }
        ImGui::Spacing();
#endif
        // For developers (viewer_state.hpp): F12 in the game too.
        section_title(tr("For developers"));
        if (begin_form("##developer_form", label_width)) {
            form_row(tr("Settings for developers (F12)"));
            bool developer = viewer::developer_mode();
            if (ImGui::Checkbox("##developer_mode", &developer)) viewer::set_developer_mode(developer);
            ImGui::EndTable();
        }
        hint(tr("Debug settings and readouts, the Performance tab and the inspector."));
    }
    ImGui::EndChild();
}

// Sound, its own page: the volume, the background and their own sounds,
// plus the RTS-compatible choices of the rail joints and body motion.
void Launcher::State::draw_sound_settings(const float height) {
    if (ImGui::BeginChild("##settings_sound", {0.0f, height}, panel_flags)) {
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float half = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
        const float label_width = std::clamp(half * 0.38f, 170.0f, 260.0f);
        section_title(tr("Sound"));
        if (begin_form("##sound_form", label_width)) {
            form_row(tr("Sound"));
            ImGui::Checkbox("##sound", &sound);
            form_row(tr("Sound volume"));
            ImGui::BeginDisabled(!sound);
            viewer::slider_with_input("##volume", &volume, 0.0f, 1.0f, "%.2f", "%.2f");
            form_row(tr("Sound in the background (minimised or behind another window)"));
            int quiet = static_cast<int>(viewer::background_sound());
            const char* choices[] = {tr("plays as in front"), tr("quieter"), tr("silent")};
            ImGui::SetNextItemWidth(220.0f);
            if (menu_combo("##background_sound", &quiet, choices, 3)) {
                viewer::set_background_sound(static_cast<viewer::BackgroundSound>(quiet));
                remember("background_sound", viewer::background_sound_key(viewer::background_sound()));
            }
            form_row(tr("Own sounds"));
            ImGui::BeginGroup();
            viewer::draw_sound_extras();
            ImGui::EndGroup();
            ImGui::EndDisabled();
            form_row(tr("Rail joints"));
            int joints = viewer::rail_joint_layout() == simulation::RailJointLayout::rts ? 1 : 0;
            const char* joint_layouts[] = {"DTRE", "RTS"};
            ImGui::SetNextItemWidth(220.0f);
            if (menu_combo("##rail_joints", &joints, joint_layouts, 2)) {
                viewer::set_rail_joint_layout(joints == 1 ? simulation::RailJointLayout::rts : simulation::RailJointLayout::openrts);
                remember("rail_joints", joints == 1 ? "rts" : "openrts");
            }
            disabled_note(joints == 1 ? tr("(as RTS: a joint every 50 m; on stretches over 2 km four joints 12.5 m apart every 600 m)")
                                                  : tr("(25 m rails; on stretches of 1 km or more between switches welded strings of about 800 m with 3 or 4 joints 12.5 m apart between them)"));
            form_row(tr("Body motion"));
            int bodies = viewer::body_motion_model() == simulation::BodyMotionModel::rts ? 1 : 0;
            const char* body_models[] = {"DTRE", "RTS"};
            ImGui::SetNextItemWidth(220.0f);
            if (menu_combo("##body_motion", &bodies, body_models, 2)) {
                viewer::set_body_motion_model(bodies == 1 ? simulation::BodyMotionModel::rts : simulation::BodyMotionModel::openrts);
                remember("body_motion", bodies == 1 ? "rts" : "openrts");
            }
            disabled_note(bodies == 1 ? tr("(as RTS: one swing that grows with the speed, sideways, up and down)")
                                                  : tr("(each body on its own springs over its bogies: the track's errors under each bogie, rail joints and switches, hunting, curves; bounce, pitch, sway, yaw and roll)"));
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
}

// ACE textures: openrts-ace, and opening .ace with it.
void Launcher::State::draw_ace_settings() {
    section_title(tr("ACE textures"));
    hint(tr("openrts-ace turns ACE textures into PNG and back (DXT1, RGB, RGB + mask, RGBA). Registered, a double click on an .ace shows it as PNG, and PNG files and folders get \"to ACE (openRTS)\" in their menu (this Windows user only)."));
    if (ace_tool().empty()) {
        warning(tr("openrts-ace is not found beside the game."));
        return;
    }
    if (ImGui::Button(tr("Open .ace with openRTS"))) {
        const int code = run_ace_tool("--register --no-wait");
        ace_status = code == 0 ? tr("Done: .ace opens with openrts-ace. If Windows still opens it with another program: Open with -> openrts-ace -> Always.")
                               : trf("openrts-ace did not finish (code %d).", code);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Remove##ace"))) {
        const int code = run_ace_tool("--unregister --no-wait");
        ace_status = code == 0 ? tr("The association is removed; .ace opens as before.") : trf("openrts-ace did not finish (code %d).", code);
    }
    if (!ace_status.empty()) hint(ace_status.c_str());
}

namespace {

// What a setting costs the processor and the video card, beside it: from
// openRTS's own frames and players' reports, roughly; coloured from grey
// (nothing) through green, yellow, orange and red to violet.
enum class Load { unknown, none, negligible, medium, above_medium, high, extreme };

[[nodiscard]] const char* load_name(const Load load) {
    switch (load) {
    case Load::unknown: return "-";
    case Load::none: return "no effect";
    case Load::negligible: return "almost none";
    case Load::medium: return "medium";
    case Load::above_medium: return "above medium";
    case Load::high: return "high";
    case Load::extreme: return "very high";
    }
    return "";
}

[[nodiscard]] ImVec4 load_colour(const Load load) {
    switch (load) {
    case Load::negligible: return {0.45f, 0.80f, 0.50f, 1.0f};
    case Load::medium: return {0.92f, 0.84f, 0.36f, 1.0f};
    case Load::above_medium: return {1.00f, 0.64f, 0.28f, 1.0f};
    case Load::high: return {1.00f, 0.40f, 0.32f, 1.0f};
    case Load::extreme: return {0.90f, 0.40f, 0.95f, 1.0f};
    default: return {0.55f, 0.58f, 0.64f, 1.0f};
    }
}

constexpr float load_width = 128.0f;

// A group's table: the setting, its control, CPU, GPU.
[[nodiscard]] bool begin_group(const char* id, const float label_width) {
    if (!ImGui::BeginTable(id, 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) return false;
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, label_width);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("CPU", ImGuiTableColumnFlags_WidthFixed, load_width);
    ImGui::TableSetupColumn("GPU", ImGuiTableColumnFlags_WidthFixed, load_width);
    ImGui::TableHeadersRow();
    return true;
}

// A row: the label, its loads, then the control's cell, where the caller
// draws the control (the whole width).
void group_row(const char* label, const Load cpu, const Load gpu) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextWrapped("%s", label);
    for (int i = 0; i < 2; ++i) {
        const Load load = i == 0 ? cpu : gpu;
        ImGui::TableSetColumnIndex(2 + i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(load_colour(load), "%s", tr(load_name(load)));
    }
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

// What a row's setting does, under its control (dim, wrapped).
void row_note(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

[[nodiscard]] Load by_steps(const float value, const float first, const float second, const Load low, const Load mid, const Load top) {
    return value <= first ? low : value <= second ? mid : top;
}

} // namespace

// Graphics: a preset, then every setting of the game's panel in groups, each
// with its load on the processor (CPU) and the video card (GPU).
void Launcher::State::draw_graphics(const float height) {
    const auto before = graphics;
    auto& g = graphics;
    auto& e = g.effects;
    if (ImGui::BeginChild("##graphics", {0.0f, height}, panel_flags)) {
        const float label_width = std::clamp(ImGui::GetContentRegionAvail().x * 0.30f, 220.0f, 360.0f);

        section_title(tr("Preset"));
        const auto preset = viewer::matching_graphics_preset(g);
        for (int i = 0; i < viewer::graphics_preset_count; ++i) {
            const auto which = static_cast<viewer::GraphicsPreset>(i);
            const bool chosen = preset && *preset == which;
            if (chosen) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.97f, 0.98f, 0.99f, 1.0f});
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{1.0f, 1.0f, 1.0f, 1.0f});
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.88f, 0.90f, 0.93f, 1.0f});
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.075f, 0.082f, 0.098f, 1.0f});
            }
            // The last, everything at its most: its name bold and red.
            const bool warns = viewer::graphics_preset_warns(which);
            if (warns) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.22f, 0.18f, 1.0f});
                if (viewer::bold_font()) ImGui::PushFont(viewer::bold_font());
            }
            if (ImGui::Button(tr(viewer::graphics_preset_name(which)), {warns ? 160.0f : 140.0f, 0.0f})) viewer::apply_graphics_preset(g, which);
            if (warns) {
                if (viewer::bold_font()) ImGui::PopFont();
                ImGui::PopStyleColor();
            }
            if (chosen) ImGui::PopStyleColor(4);
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        if (preset) {
            ImGui::TextUnformatted("");
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.961f, 0.969f, 0.980f, 1.0f});
            auto* font = ui::bold_text_font() ? ui::bold_text_font() : ui::button_font();
            if (font) ImGui::PushFont(font);
            ImGui::TextUnformatted(tr("Custom (changed by hand)"));
            if (font) ImGui::PopFont();
            ImGui::PopStyleColor();
        }
        hint(preset ? tr(viewer::graphics_preset_note(*preset))
                    : tr("A preset sets the costly settings together: the shadows (by rays too), the ambient occlusion, the lamp and cloud shadows, how "
                         "far the world, the grass and the relief are drawn. Anti-aliasing and the look (HDR, exposure, the lamps' strength, the sky "
                         "and the water) stay as they are."));
        section_title(tr("Your presets (to share with other players)"));
        viewer::draw_own_graphics_presets(own_presets, g, 260.0f);
        ImGui::Spacing();
        // The load's scale, in its colours.
        disabled_note(tr("The load on the processor (CPU) and the video card (GPU):"));
        for (const Load load : {Load::none, Load::negligible, Load::medium, Load::above_medium, Load::high, Load::extreme}) {
            ImGui::SameLine();
            ImGui::TextColored(load_colour(load), "%s", tr(load_name(load)));
        }

        section_title(tr("Screen"));
        if (begin_group("##screen", label_width)) {
            int backend = 0;
            if (const auto key = remembered("backend"))
                backend = static_cast<int>(renderer::parse_graphics_backend(*key).value_or(renderer::GraphicsBackend::automatic));
            const char* backends[] = {tr("Automatic"), "Vulkan", "DirectX 12", "OpenGL"};
            group_row(tr("Graphics API"), Load::unknown, Load::unknown);
            if (menu_combo("##backend", &backend, backends, 4))
                remember("backend", renderer::graphics_backend_key(static_cast<renderer::GraphicsBackend>(backend)));
            row_note(tr("Automatic: DirectX 12, else Vulkan. Try Vulkan if the game does not start or the screen stays black; OpenGL is for old cards, the experimental renderer does not work there."));
            {
                int mode = static_cast<int>(window_mode);
                const char* modes[] = {viewer::window_mode_name(viewer::WindowMode::windowed),
                                       viewer::window_mode_name(viewer::WindowMode::borderless),
                                       viewer::window_mode_name(viewer::WindowMode::fullscreen)};
                group_row(tr("Window mode"), Load::none, Load::none);
                if (menu_combo("##window_mode", &mode, modes, viewer::window_mode_count)) {
                    window_mode = static_cast<viewer::WindowMode>(mode);
                    remember("window_mode", viewer::window_mode_key(window_mode));
                }
            }
            group_row(tr("VSync"), Load::none, Load::none);
            ImGui::Checkbox("##vsync", &vsync);
            {
                // One slider: 30..500, its right end "no limit".
                int shown = fps_limit == 0 ? viewer::max_fps_limit + 1 : fps_limit;
                const std::string format = shown > viewer::max_fps_limit ? std::string(tr("no limit")) : std::string(tr("%d frames/s"));
                group_row(tr("FPS limit"), Load::unknown, Load::unknown);
                if (ImGui::SliderInt("##fps_limit", &shown, viewer::min_fps_limit, viewer::max_fps_limit + 1, format.c_str(),
                                     ImGuiSliderFlags_AlwaysClamp)) {
                    fps_limit = shown > viewer::max_fps_limit ? 0 : shown;
                    remember("fps_limit", std::to_string(fps_limit));
                }
                row_note(tr("In the background (another window in front, or minimised): at most 30 frames/s."));
            }
            group_row(tr("VR headset (OpenXR)"), Load::unknown, Load::unknown);
#ifdef OPENRTS_HAS_XR
            ImGui::Checkbox("##vr", &vr);
            group_row(tr("VR resolution"), Load::high, Load::high);
            ImGui::BeginDisabled(!vr);
            ImGui::SliderInt("##vr_scale", &vr_scale, 50, 250, tr("%d%% of the headset's"), ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            row_note(tr("Above 100%: sharper, fewer jagged edges (the headset takes the picture down), the video card works harder."));
            row_note(tr("Seated in the cab, the keyboard and the mouse. The view centred again: Insert, or the left controller's menu button. Start SteamVR or the headset's app first."));
#else
            ImGui::BeginDisabled();
            ImGui::Checkbox("##vr", &vr);
            ImGui::EndDisabled();
            row_note(tr("This build has no VR (it needs openRTS's own wgpu-native)."));
#endif
            {
                constexpr std::uint32_t counts[] = {1, 2, 4, 8};
                const char* names[] = {tr("no anti-aliasing"), "2x", "4x", "8x"};
                int index = 2;
                for (int i = 0; i < 4; ++i) {
                    if (counts[i] == g.msaa) index = i;
                }
                group_row(tr("Anti-aliasing (MSAA)"), Load::none, g.msaa >= 8 ? Load::high : Load::above_medium);
                if (menu_combo("##msaa", &index, names, 4)) g.msaa = counts[index];
                if (g.msaa <= 1)
                    row_note(tr("Without it RTS's content loses its alpha to coverage: glass and see-through overlays hide what is drawn behind them, thin wires break up."));
                else if (g.msaa != 4)
                    row_note(tr("2x and 8x where the video card takes them, else 4x. RTS draws with 4x."));
            }
            {
                int fsr_mode = std::clamp(remembered_int("effect_fsr", 0), 0, 12);
                const char* fsr_modes[] = {tr("off"),
                                           tr("FSR 1: Quality (67 %)"), tr("FSR 1: Balanced (58 %)"),
                                           tr("FSR 1: Performance (50 %)"), tr("FSR 1: Ultra Performance (33 %)"),
                                           tr("FSR 2: Quality (67 %)"), tr("FSR 2: Balanced (58 %)"),
                                           tr("FSR 2: Performance (50 %)"), tr("FSR 2: Ultra Performance (33 %)"),
                                           tr("FSR 3: Quality (67 %)"), tr("FSR 3: Balanced (58 %)"),
                                           tr("FSR 3: Performance (50 %)"), tr("FSR 3: Ultra Performance (33 %)")};
                group_row(tr("AMD FSR (upscaling)"), Load::none, fsr_mode == 0 ? Load::none : Load::medium);
                if (menu_combo("##fsr", &fsr_mode, fsr_modes, static_cast<int>(std::size(fsr_modes)))) {
                    remember("effect_fsr", std::to_string(fsr_mode));
                    if (fsr_mode != 0) {
                        g.experimental = true;
                        g.hdr = true;
                    }
                }
                row_note(tr("Vulkan or Direct3D 12: FSR 1 is spatial, FSR 2/3 temporal; the scene is drawn smaller and the window's picture made from it. FSR 3 can also make a frame between two drawn ones. The game's Graphics panel has the same switch."));
            }
            {
                float shown = game_fov();
                group_row(tr("Field of view"), Load::negligible, Load::negligible);
                if (viewer::slider_with_input("##fov", &shown, 15.0f, 100.0f, tr("%.1f degrees"), "%.1f")) {
                    fov = shown;
                    remember("fov", std::to_string(shown));
                }
                if (!fov) row_note(tr("RTS's, from its config.ini, until changed here or in the game (Num+ / Num-)."));
            }
            ImGui::EndTable();
        }
        hint(tr("Window mode: full screen takes the monitor in its own mode; a borderless window covers it and Alt+Tab is quicker. In the game Alt+Enter switches between the window and full screen."));

        section_title(tr("Renderer"));
        // It does not run on OpenGL (chosen above: the automatic one may still
        // come to it, the game's panel says so then).
        const auto chosen_api = remembered("backend");
        const bool on_opengl = chosen_api && renderer::parse_graphics_backend(*chosen_api) == renderer::GraphicsBackend::opengl;
        if (begin_group("##renderer", label_width)) {
            group_row(tr("Experimental renderer"), Load::negligible, Load::medium);
            ImGui::BeginDisabled(on_opengl);
            ImGui::Checkbox("##experimental", &g.experimental);
            ImGui::EndDisabled();
            if (on_opengl) row_note(tr("Not available on OpenGL: choose Vulkan or DirectX 12 (Graphics API)."));
            row_note(tr("openRTS's own lighting, with the shadows, the ambient occlusion and the lamps below. Off: as RTS draws. On by default; on graphics built into the processor (Intel HD/UHD, AMD Radeon Graphics) only when switched on here, since there it draws about twice as slowly as RTS's way even with the shadows off: at a low frame rate switch it off first."));
            group_row("HDR", Load::none, Load::negligible);
            ImGui::Checkbox("##hdr", &g.hdr);
            ImGui::SameLine();
            disabled_note(tr("tone curve with the experimental renderer"));
            if (g.hdr) {
                const char* curves[] = {tr("none (as RTS)"), "Khronos PBR Neutral", "AgX (punchy)", "ACES", tr("auto: Khronos by day, AgX by night"),
                                        tr("auto: ACES by day, AgX by night")};
                group_row(tr("Tone curve"), Load::none, Load::none);
                menu_combo("##tone", &g.tone_curve, curves, 6);
                group_row(tr("Exposure"), Load::none, Load::none);
                viewer::slider_with_input("##exposure", &g.exposure, 0.25f, 4.0f, "%.2f", "%.2f", ImGuiSliderFlags_Logarithmic);
                group_row(tr("Auto exposure"), Load::none, Load::negligible);
                ImGui::Checkbox("##auto_exposure", &g.auto_exposure.on);
                ImGui::SameLine();
                disabled_note(tr("the picture gets used to the light, as an eye"));
                if (g.auto_exposure.on) {
                    group_row(tr("Auto exposure strength"), Load::none, Load::none);
                    viewer::slider_with_input("##auto_exposure_strength", &g.auto_exposure.strength, 0.0f, 1.0f, "%.2f", "%.2f");
                }
                if (g.tone_curve == 4 || g.tone_curve == 5) {
                    group_row(tr("Night exposure"), Load::none, Load::none);
                    viewer::slider_with_input("##night_exposure", &g.night_exposure, 0.5f, 6.0f, "%.2f", "%.2f", ImGuiSliderFlags_Logarithmic);
                }
                group_row(tr("Saturation"), Load::none, Load::none);
                viewer::slider_with_input("##saturation", &g.saturation, 0.5f, 1.8f, "%.2f", "%.2f");
                group_row(tr("HDR output"), Load::none, Load::negligible);
                ImGui::Checkbox("##hdr_output", &g.hdr_output);
                ImGui::SameLine();
                disabled_note(tr("to an HDR monitor: DirectX 12 or Vulkan, HDR on in Windows"));
                if (g.hdr_output) {
                    group_row(tr("Paper white"), Load::none, Load::none);
                    viewer::slider_with_input("##hdr_paper_white", &g.hdr_paper_white, 80.0f, 600.0f, tr("%.0f nits"), "%.0f");
                    group_row(tr("Monitor peak"), Load::none, Load::none);
                    viewer::slider_with_input("##hdr_peak", &g.hdr_peak, 200.0f, 4000.0f, tr("%.0f nits"), "%.0f", ImGuiSliderFlags_Logarithmic);
                }
            }
            ImGui::EndTable();
        }

        // The experimental renderer's own.
        if (on_opengl) warning(tr("Not available on OpenGL: choose Vulkan or DirectX 12 (Graphics API)."));
        else if (!g.experimental) warning(tr("The shadows, the ambient occlusion and the lamps below work with the experimental renderer only."));
        ImGui::BeginDisabled(!g.experimental || on_opengl);
        section_title(tr("Shadows"));
        if (begin_group("##shadows", label_width)) {
            group_row(tr("Sun shadows"), Load::above_medium, Load::high);
            ImGui::Checkbox("##shadows", &e.shadows);
            ImGui::BeginDisabled(!e.shadows);
            group_row(tr("Shadow distance"), by_steps(e.shadow_distance, 250.0f, 500.0f, Load::medium, Load::above_medium, Load::high),
                      by_steps(e.shadow_distance, 250.0f, 500.0f, Load::medium, Load::above_medium, Load::high));
            viewer::slider_with_input("##shadow_distance", &e.shadow_distance, 100.0f, 1000.0f, tr("%.0f m"), "%.0f");
            {
                const char* sizes[] = {"1024", "2048", "4096"};
                int quality = e.shadow_map_size <= 1024 ? 0 : e.shadow_map_size >= 4096 ? 2 : 1;
                const Load loads[] = {Load::medium, Load::above_medium, Load::high};
                group_row(tr("Shadow quality"), Load::none, loads[quality]);
                if (menu_combo("##shadow_quality", &quality, sizes, 3)) e.shadow_map_size = 1024u << quality;
                row_note(tr("Texels a side of each cascade's map: sharper shadows, more video memory (4096: 64 MB a cascade)."));
            }
            {
                int cascades = static_cast<int>(e.shadow_cascades);
                const Load load = cascades <= 2 ? Load::medium : cascades == 3 ? Load::above_medium : Load::high;
                group_row(tr("Shadow cascades"), load, load);
                if (ImGui::SliderInt("##shadow_cascades", &cascades, 2, 4)) e.shadow_cascades = static_cast<std::uint32_t>(cascades);
                row_note(tr("Pieces the shadow distance is split into: more keeps the middle distance sharp, each one more pass."));
            }
            group_row(tr("Shadow softness"), Load::none, Load::negligible);
            viewer::slider_with_input("##shadow_softness", &e.shadow_softness, 0.5f, 4.0f, "%.1f", "%.1f");
            group_row(tr("Shadow cache (what stays still)"), Load::negligible, Load::negligible);
            ImGui::Checkbox("##shadow_cache", &e.cache_far_cascades);
            row_note(tr("The terrain, trees and buildings are drawn into the sun's shadows once and kept, only the strips the view moves into again; trains, cars and moving parts every frame. Video memory: a map a cascade more (64 MB at 4096)."));
            group_row(tr("Sharp shadows in the cab"), Load::medium, Load::medium);
            ImGui::Checkbox("##shadow_cab", &e.cab_shadows);
            row_note(tr("A shadow map of its own around the cab: sharp edges on the desk, one more pass."));
            group_row(tr("Shadows by rays"), Load::negligible, Load::medium);
            ImGui::Checkbox("##shadow_rays", &e.ray_shadows);
            row_note(tr("The models' shadows from the sun traced by rays: exact and sharp, wires and posts too. Only graphics cards with ray tracing (GeForce RTX, Radeon RX 6000 and later, Arc); without it the shadow maps."));
            ImGui::EndDisabled();
            ImGui::EndTable();
        }

        section_title(tr("Ambient occlusion"));
        if (begin_group("##occlusion", label_width)) {
            group_row(tr("Ambient occlusion, GTAO"), Load::medium, e.occlusion_low ? Load::high : Load::extreme);
            ImGui::Checkbox("##ao", &e.ambient_occlusion);
            row_note(tr("Darkens the sky light in corners and creases, from the depth of the scene."));
            ImGui::BeginDisabled(!e.ambient_occlusion);
            group_row(tr("Occlusion quality"), Load::none, e.occlusion_low ? Load::high : Load::extreme);
            if (ImGui::RadioButton(tr("low (half resolution, several times faster)"), e.occlusion_low)) e.occlusion_low = true;
            ImGui::SameLine();
            if (ImGui::RadioButton(tr("high##occlusion"), !e.occlusion_low)) e.occlusion_low = false;
            ImGui::EndDisabled();
            // The sky seen by rays (effects/ray_sky): rays a pixel, their reach.
            group_row(tr("The sky's light by rays"), Load::none, e.ray_sky >= 2 ? Load::extreme : e.ray_sky == 1 ? Load::high : Load::none);
            for (const std::uint32_t count : {0u, 1u, 2u, 4u}) {
                if (count > 0) ImGui::SameLine();
                const char* names[] = {"off##sky_rays", "1 ray a pixel", "2 rays a pixel", "", "4 rays a pixel"};
                if (ImGui::RadioButton(tr(names[count]), e.ray_sky == count)) e.ray_sky = count;
            }
            row_note(tr("Rays from every surface into the sky above it: what they meet hides the sky's light and its reflection. A cab is lit by its windows, the ground under a car and a platform under its roof go dark. Only graphics cards with ray tracing (GeForce RTX, Radeon RX 6000 and later, Arc)."));
            ImGui::BeginDisabled(e.ray_sky == 0);
            group_row(tr("Sky rays' reach, m"), Load::none, Load::none);
            viewer::slider_with_input("##sky_rays_reach", &e.ray_sky_reach, 10.0f, 400.0f, "%.0f", "%.0f");
            row_note(tr("How far a ray looks for what hides the sky: farther finds a hill or a building across the street, and costs more."));
            group_row(tr("Denoise the rays (SVGF): even light without grain and blotches"), Load::negligible,
                      e.ray_sky > 0 && e.ray_sky_denoise ? Load::medium : Load::none);
            ImGui::Checkbox("##sky_denoise", &e.ray_sky_denoise);
            row_note(tr("Five passes of an edge-aware filter over the rays' light, after its frames are averaged: a wall's corner and a shade's edge stay sharp, the grain between goes. Off: the frames' average alone."));
            group_row(tr("Light thrown back by rays (lamps, sun, sky)"), Load::negligible, e.ray_bounce ? Load::high : Load::none);
            ImGui::Checkbox("##sky_bounce", &e.ray_bounce);
            row_note(tr("The same rays: where one meets a wall, a platform or a desk, their light (the lamps', the cab's, the sun's, as the last frame drew them) lights the surface. A station under its lamps lights the cars at night, the sun on the floor lights the cab. Needs the sky's light by rays."));
            ImGui::BeginDisabled(!e.ray_bounce);
            group_row(tr("Light thrown back's strength"), Load::none, Load::none);
            viewer::slider_with_input("##sky_bounce_strength", &e.ray_bounce_strength, 0.0f, 2.0f, "%.2f", "%.2f");
            group_row(tr("Light from what is off the screen or hidden (kept in the world)"), Load::negligible,
                      e.ray_bounce && e.ray_bounce_world ? Load::medium : Load::none);
            ImGui::Checkbox("##sky_bounce_world", &e.ray_bounce_world);
            row_note(tr("The light of what the rays meet is kept in cells of the world: a lamp, a lit platform, the sunlit ballast go on lighting what is near them when they are off the screen or behind something, and what was never seen is lit by its cell's own rays. Off: only what the last frame showed throws light."));
            group_row(tr("Reflections by rays: on the screen, then through the scene (PBR)"), Load::negligible,
                      e.ray_bounce && e.ray_reflections ? Load::high : Load::none);
            ImGui::Checkbox("##sky_reflect", &e.ray_reflections);
            row_note(tr("A glossy surface (a car's paint, a polished desk, a wet-looking floor) reflects what is round it, not the sky alone: a ray from each of its pixels goes first along the screen (what the frame shows), then through the scene where the screen has it not (off the screen, behind something). Only with the experimental shading path's PBR and the light thrown back; glass and water keep the sky's reflection."));
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndTable();
        }

        section_title("Bloom");
        if (begin_group("##bloom", label_width)) {
            group_row(tr("Bloom: light spreads round lamps, signals and the sun (HDR)"), Load::negligible, Load::negligible);
            ImGui::Checkbox("##bloom", &e.bloom);
            row_note(tr("The lights' glow and what is brighter than white, spread round them as an eye and a lens scatter it."));
            ImGui::BeginDisabled(!e.bloom);
            group_row(tr("Bloom strength"), Load::none, Load::none);
            viewer::slider_with_input("##bloom_strength", &e.bloom_strength, 0.0f, 3.0f, "%.2f", "%.2f");
            group_row(tr("At night from the textures' brightest too (lamps' bulbs, lit windows, signs)"), Load::none, Load::none);
            ImGui::Checkbox("##bloom_textures", &e.bloom_textures);
            row_note(tr("Only what a texture paints near white: a dark wall, or a lamp's light painted onto a platform, does not glow. Off: only the signals, the train's lights and the sun."));
            ImGui::EndDisabled();
            group_row(tr("Light shafts: the sun's beams in the air through trees, windows and clouds (HDR, not as in RTS)"), Load::negligible,
                      Load::medium);
            ImGui::Checkbox("##light_shafts", &e.light_shafts);
            row_note(tr("Each pixel's view ray marched through the sun shadows and the clouds' at half the screen's size: the shadows stand in the air as beams. They need the sun shadows."));
            ImGui::BeginDisabled(!e.light_shafts);
            group_row(tr("Light shafts' strength"), Load::none, Load::none);
            viewer::slider_with_input("##shafts_strength", &e.light_shafts_strength, 0.0f, 4.0f, "%.2f", "%.2f");
            ImGui::EndDisabled();
            ImGui::EndTable();
        }

        section_title(tr("Lamps"));
        if (begin_group("##lamps", label_width)) {
            group_row(tr("Every lamp, clustered"), Load::negligible, Load::medium);
            ImGui::Checkbox("##clusters", &e.clustered_lights);
            row_note(tr("Every lamp and headlight near the camera lights the scene, not RTS's nine a ring."));
            {
                int count = static_cast<int>(e.lamp_shadows);
                const Load load = count == 0 ? Load::none : count <= 2 ? Load::medium : count <= 4 ? Load::above_medium : Load::high;
                group_row(tr("Lamp shadows"), load, load);
                if (ImGui::SliderInt("##lamp_shadows", &count, 0, static_cast<int>(renderer::SceneEffects::max_lamp_shadows)))
                    e.lamp_shadows = static_cast<std::uint32_t>(count);
                row_note(tr("Lamps that throw shadows: those lighting the cab (or the view) most, by power, direction and reach, so a floodlight does not shine through the roof. Each is one more pass."));
            }
            {
                const Load load = g.light_range < 1.0f ? Load::negligible : g.light_range <= 1000.0f ? Load::medium : Load::above_medium;
                group_row(tr("Light range"), load, load);
                viewer::slider_with_input("##light_range", &g.light_range, 0.0f, 3000.0f, g.light_range < 1.0f ? tr("as RTS") : tr("%.0f m"), "%.0f");
                row_note(tr("How far the scenery's lamps and floodlights still light the scene; at 0 as RTS's MaxLightDistance."));
            }
            group_row(tr("Signals light the track and their hoods (experimental renderer)"), Load::none, Load::negligible);
            ImGui::Checkbox("##signal_lamps", &e.signal_lamps);
            group_row(tr("Signal lamps light up and go out gradually (experimental renderer)"), Load::none, Load::none);
            ImGui::Checkbox("##gradual_signals", &e.gradual_signals);
            group_row(tr("Lamps' light in the air (experimental renderer)"), Load::none, Load::above_medium);
            ImGui::Checkbox("##lamp_air", &e.lamp_air);
            ImGui::BeginDisabled(!e.lamp_air);
            group_row(tr("Strength of the light in the air"), Load::none, Load::none);
            viewer::slider_with_input("##lamp_air_strength", &e.lamp_air_strength, 0.0f, 4.0f, "%.2f", "%.2f");
            ImGui::EndDisabled();
            group_row(tr("Headlight reach"), Load::none, Load::negligible);
            viewer::slider_with_input("##headlight_reach", &g.headlight_reach, 1.0f, 5.0f, "x%.1f", "%.1f");
            row_note(tr("How far the trains' headlights and searchlights reach, as a factor of their .eng; 1 as RTS."));
            group_row(tr("Physical light falloff"), Load::none, Load::none);
            ImGui::Checkbox("##light_falloff", &g.physical_light);
            row_note(tr("Headlights and lamps fall off as 1/distance squared with a soft cone edge; off: the RTS light shapes."));
            group_row(tr("Lamps in daylight"), Load::none, Load::none);
            viewer::slider_with_input("##lamps_daylight", &e.lamps_in_daylight, 0.0f, 1.0f, "%.2f", "%.2f");
            row_note(tr("How strong lamps are in full daylight against the night: an eye used to the sun hardly sees a cab lamp. 1: as at night."));
            group_row(tr("Night sky light"), Load::none, Load::none);
            viewer::slider_with_input("##night_ambient", &g.night_ambient, 0.5f, 8.0f, "%.2f", "%.2f", ImGuiSliderFlags_Logarithmic);
            row_note(tr("The environment's ambient light at night, as a factor: the unlit surroundings brighter, the lamps as they are. No effect by day."));
            group_row(tr("Ground bounce"), Load::none, Load::negligible);
            viewer::slider_with_input("##ground_bounce", &e.ground_bounce, 0.0f, 0.5f, "%.2f", "%.2f");
            row_note(tr("Light the sunlit ground throws back onto bogies and the underframe, as the ground's reflectance (ballast and grass about 0.2). 0: none."));
            group_row(tr("Light in the cab by day"), Load::none, Load::negligible);
            viewer::slider_with_input("##indoor_light", &e.indoor_light, 0.0f, 1.0f, "%.2f", "%.2f");
            row_note(tr("The sun through the windows and the sky's light thrown about the cab or salon you are in, which the shadows alone leave dark. 0: none."));
            group_row(tr("A lamp throws no shadow of its own model"), Load::negligible, Load::none);
            ImGui::Checkbox("##lamp_own_model", &g.lamp_own_model);
            ImGui::EndTable();
        }
        ImGui::EndDisabled();

        section_title(tr("Sky and water"));
        if (begin_group("##sky", label_width)) {
            group_row(tr("openRTS sky: atmosphere, volumetric clouds (not as in RTS)"), Load::negligible, Load::above_medium);
            ImGui::Checkbox("##native_sky", &g.native_sky);
            ImGui::BeginDisabled(!g.native_sky);
            group_row(tr("Cloud cover by the weather (clear 42 %, snow 95 %, rain 92 %, thunderstorm 97 %)"), Load::none, Load::none);
            ImGui::Checkbox("##cloud_cover_weather", &g.cloud_cover_weather);
            ImGui::BeginDisabled(g.cloud_cover_weather);
            group_row(tr("Cloud cover"), Load::none, Load::negligible);
            viewer::slider_with_input("##cloud_cover", &g.cloud_cover, 0.0f, 100.0f, "%.0f %%", "%.0f");
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!g.experimental);
            group_row(tr("Cloud shadows on the ground (experimental renderer)"), Load::none, Load::medium);
            ImGui::Checkbox("##cloud_shadows", &g.cloud_shadows);
            ImGui::BeginDisabled(!g.cloud_shadows);
            group_row(tr("Cloud shadow darkness (the sun a thick cloud takes)"), Load::none, Load::none);
            viewer::slider_with_input("##cloud_shadow_darkness", &g.cloud_shadow_darkness, 0.0f, 100.0f, "%.0f %%", "%.0f");
            group_row(tr("Cloud shadow sharpness (1: soft, as the clouds)"), Load::none, Load::none);
            viewer::slider_with_input("##cloud_shadow_sharpness", &g.cloud_shadow_sharpness, 1.0f, 10.0f, "%.1f", "%.1f");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!g.experimental);
            group_row(tr("Aerial perspective"), Load::none, Load::negligible);
            ImGui::Checkbox("##aerial", &e.aerial_perspective);
            row_note(tr("Distance haze thinning with height and brighter towards the sun, instead of RTS's linear fog."));
            ImGui::BeginDisabled(!e.aerial_perspective);
            group_row(tr("Mist (experimental renderer)"), Load::none, Load::negligible);
            viewer::slider_with_input("##mist", &e.mist, 0.0f, 3.0f, e.mist <= 0.0f ? tr("no mist") : "x%.2f", "%.2f");
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!e.aerial_perspective || e.mist <= 0.0f);
            group_row(tr("Morning mist and dew (experimental renderer)"), Load::none, Load::medium);
            ImGui::Checkbox("##ground_mist", &e.ground_mist);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!g.pbr);
            group_row(tr("Wet surfaces (experimental renderer)"), Load::none, Load::medium);
            ImGui::Checkbox("##wet_surfaces", &e.wet_surfaces);
            ImGui::BeginDisabled(!e.wet_surfaces);
            group_row(tr("Puddles (experimental renderer)"), Load::none, Load::negligible);
            ImGui::Checkbox("##puddles", &e.puddles);
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            group_row(tr("openRTS water: waves, sky reflection, soft shores (not as in RTS)"), Load::none, Load::medium);
            ImGui::Checkbox("##native_water", &g.native_water);
            ImGui::EndTable();
        }

        section_title(tr("World"));
        if (begin_group("##world", label_width)) {
            // The game's Esc menu rows (graphics_quality.hpp): a list of its
            // levels, what the chosen one does under it.
            const auto quality_list = [&g](const char* id, const viewer::QualityRow row) {
                int level = viewer::quality_level(g, row);
                std::vector<const char*> names;
                for (int i = 0; i < viewer::quality_level_count(row); ++i) names.push_back(tr(viewer::quality_level_name(row, i)));
                if (ImGui::Combo(id, &level, names.data(), static_cast<int>(names.size()))) viewer::set_quality_level(g, row, level);
                row_note(tr(viewer::quality_level_about(row, viewer::quality_level(g, row))));
            };
            // The effects the game's World tab has as well: the viewer reads
            // them from these keys when a game starts.
            {
                bool precipitation = remembered("world_precipitation").value_or("1") != "0";
                group_row(tr("Rain and snow (with the snow lying on the models)"), Load::negligible, Load::medium);
                if (ImGui::Checkbox("##world_precipitation", &precipitation))
                    remember("world_precipitation", precipitation ? "1" : "0");
                row_note(tr("Off: no rain or snow at all, and nothing settles on the trains, the buildings and the ground."));
            }
            {
                bool traffic = remembered("world_traffic").value_or("1") != "0";
                group_row(tr("Cars on the roads"), Load::negligible, Load::negligible);
                if (ImGui::Checkbox("##world_traffic", &traffic)) remember("world_traffic", traffic ? "1" : "0");
            }
            {
                bool smoke = remembered("world_smoke").value_or("1") != "0";
                group_row(tr("Diesel smoke"), Load::none, Load::negligible);
                if (ImGui::Checkbox("##world_smoke", &smoke)) remember("world_smoke", smoke ? "1" : "0");
            }
            {
                int dust = std::clamp(remembered_int("world_snow_dust", 2), 0, 2);
                const char* levels[] = {tr("off##snow_dust"), tr("little##snow_dust"), tr("normal##snow_dust")};
                group_row(tr("Snow thrown up from under the wheels"), Load::none, Load::negligible);
                ImGui::SetNextItemWidth(200.0f);
                if (menu_combo("##world_snow_dust", &dust, levels, 3)) remember("world_snow_dust", std::to_string(dust));
            }            {
                bool rain_glass = remembered("world_rain_glass").value_or("1") != "0";
                group_row(tr("Raindrops on the cab's glass"), Load::none, Load::negligible);
                if (ImGui::Checkbox("##world_rain_glass", &rain_glass))
                    remember("world_rain_glass", rain_glass ? "1" : "0");
            }
            {
                bool own = remembered("world_own_precipitation").value_or("1") != "0";
                group_row(tr("Rain and snow: DTRE's"), Load::none, Load::negligible);
                if (ImGui::Checkbox("##world_own_precipitation", &own))
                    remember("world_own_precipitation", own ? "1" : "0");
                row_note(tr("Off: RTS's sprites; on: DTRE's own rain streaks and snowflakes, carried by the wind."));
                ImGui::BeginDisabled(!own);
                group_row(tr("Rain and snow reach"), Load::none, Load::none);
                float reach = std::clamp(static_cast<float>(std::atof(remembered("world_precipitation_reach").value_or("30").c_str())), 18.0f, 60.0f);
                if (viewer::slider_with_input("##world_precipitation_reach", &reach, 18.0f, 60.0f, tr("%.0f m"), "%.0f"))
                    remember("world_precipitation_reach", std::to_string(reach));
                ImGui::EndDisabled();
            }
            {
                int strength = std::clamp(remembered_int("world_precipitation_strength", 0), 0, 5);
                const char* strengths[] = {tr("as the weather"), tr("drizzle"), tr("rain##strength"), tr("downpour"), tr("my own##strength"), tr("blizzard")};
                group_row(tr("Rain and snow strength"), Load::none, Load::none);
                ImGui::SetNextItemWidth(200.0f);
                if (menu_combo("##world_precipitation_strength", &strength, strengths, 6))
                    remember("world_precipitation_strength", std::to_string(strength));
                if (strength == 4) {
                    group_row(tr("Its strength"), Load::none, Load::none);
                    float custom = std::clamp(static_cast<float>(std::atof(remembered("world_precipitation_custom").value_or("1").c_str())), 0.1f, 3.0f);
                    if (viewer::slider_with_input("##world_precipitation_custom", &custom, 0.1f, 3.0f, "%.2f", "%.2f"))
                        remember("world_precipitation_custom", std::to_string(custom));
                }
            }
            {
                bool eddies = remembered("world_snow_eddies").value_or("0") == "1";
                group_row(tr("Snow whirls in the wind's eddies (each flake on its own path)"), Load::none, Load::negligible);
                if (ImGui::Checkbox("##world_snow_eddies", &eddies))
                    remember("world_snow_eddies", eddies ? "1" : "0");
                ImGui::BeginDisabled(!eddies);
                group_row(tr("The wind flows round the trains and shelters"), Load::none, Load::medium);
                bool volume = remembered("world_snow_volume").value_or("0") == "1";
                if (ImGui::Checkbox("##world_snow_volume", &volume)) remember("world_snow_volume", volume ? "1" : "0");
                ImGui::EndDisabled();
            }
            {
                bool fog = remembered("world_precipitation_fog").value_or("1") != "0";
                group_row(tr("Fog in rain and snow"), Load::none, Load::negligible);
                if (ImGui::Checkbox("##world_precipitation_fog", &fog))
                    remember("world_precipitation_fog", fog ? "1" : "0");
                ImGui::BeginDisabled(!fog);
                group_row(tr("How far one sees in rain and snow"), Load::none, Load::none);
                float reach = std::clamp(static_cast<float>(std::atof(remembered("world_precipitation_fog_reach").value_or("1").c_str())), 0.5f, 4.0f);
                if (viewer::slider_with_input("##world_precipitation_fog_reach", &reach, 0.5f, 4.0f, "x%.1f", "%.1f"))
                    remember("world_precipitation_fog_reach", std::to_string(reach));
                ImGui::EndDisabled();
            }
            {
                int level = viewer::quality_level(g, viewer::QualityRow::people);
                group_row(tr("People on the platforms"), Load::none, level == 0 ? Load::none : Load::negligible);
                const char* names[] = {tr("No people"), tr("Few"), tr("Many")};
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##platform_people", &level, names, 3)) viewer::set_quality_level(g, viewer::QualityRow::people, level);
            }
            {
                const int level = viewer::quality_level(g, viewer::QualityRow::mirrors);
                group_row(tr("Side mirrors"), level == 0 ? Load::none : Load::negligible, level == 0 ? Load::none : Load::negligible);
                quality_list("##side_mirrors", viewer::QualityRow::mirrors);
            }
            group_row(tr("Keep trees off tracks and roads (not as in RTS)"), Load::negligible, Load::none);
            ImGui::Checkbox("##forest_clearance", &g.forest_clearance);
            ImGui::BeginDisabled(!g.forest_clearance);
            group_row(tr("Trees from the track's or road's edge"), Load::none, Load::none);
            viewer::slider_with_input("##forest_clearance_distance", &g.forest_clearance_distance, 0.5f, 20.0f, tr("%.1f m"), "%.1f");
            ImGui::EndDisabled();
            group_row(tr("Signal lights at the lens's size, far off a dot (not as in RTS)"), Load::none, Load::none);
            ImGui::Checkbox("##signal_lights", &g.signal_lights_real_size);
            group_row(tr("Night textures of the models"), Load::none, g.night_textures && g.night_over_day ? Load::negligible : Load::none);
            {
                const char* modes[] = {tr("Off: the day's textures"), tr("As in RTS: the whole building glows"),
                                       tr("Only the windows and lamps glow (new renderer)")};
                int mode = !g.night_textures ? 0 : g.night_over_day ? 2 : 1;
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::Combo("##night_textures", &mode, modes, 3)) {
                    g.night_textures = mode != 0;
                    g.night_over_day = mode == 2;
                }
            }
            group_row(tr("Sharp cab screens: drawn at a higher resolution (not as in RTS)"), Load::negligible, Load::negligible);
            ImGui::Checkbox("##screen_supersampling", &g.screen_supersampling);
            group_row(tr("Smooth the compression blocks of the trains' textures (BC7, not as in RTS)"), Load::medium, Load::negligible);
            ImGui::Checkbox("##smooth_train_textures", &g.smooth_train_textures);
            row_note(tr("DXT1's 4x4 blocks in the shade of cars and cabs smoothed; the first load of a train a few seconds longer, then from the cache; twice the video memory for the trains."));
            group_row(tr("Uncompressed textures and PBR maps (BC7, normals BC5)"), Load::none, Load::none);
            {
                const char* modes[] = {tr("Don't compress (as in RTS)"), tr("Compress, not kept on disk"), tr("Compress and keep on disk")};
                ImGui::SetNextItemWidth(-1.0f);
                menu_combo("##compress_textures", &g.compress_textures, modes, 3);
            }
            row_note(tr("Compressed: a quarter of their video memory, barely seen; for cards with 8 GB and less. Kept on disk: the first load of a route or train longer, then read from the cache. Not kept: every load longer, nothing written."));
            {
                // The disk cache (renderer/bc7.hpp): counted every 2 s while shown.
                static renderer::TextureCacheSize cache_size;
                static double counted_at = -100.0;
                const auto folder = viewer::user_data_directory() / "texture_cache" / "bc7";
                if (ImGui::GetTime() - counted_at > 2.0) {
                    cache_size = renderer::texture_cache_size(folder);
                    counted_at = ImGui::GetTime();
                }
                group_row(tr("The compressed textures' cache on disk"), Load::none, Load::none);
                ImGui::Text(tr("%.0f MB, %llu files"), static_cast<double>(cache_size.bytes) / 1048576.0,
                            static_cast<unsigned long long>(cache_size.files));
                ImGui::SameLine();
                if (ImGui::Button(tr("Clear the cache"))) {
                    renderer::clear_texture_cache(folder);
                    counted_at = -100.0;
                }
                row_note(tr("The trains' smoothed textures and the compressed ones; cleared, they are made again on the next load."));
            }
            group_row(tr("Relief by the materials' height maps (parallax, not as in RTS)"), Load::negligible, Load::none);
            ImGui::Checkbox("##parallax", &g.effects.parallax);
            ImGui::BeginDisabled(!g.effects.parallax);
            group_row(tr("Relief out to"), Load::none, Load::none);
            viewer::slider_with_input("##parallax_distance", &g.effects.parallax_distance, 5.0f, 100.0f, tr("%.0f m"), "%.0f");
            ImGui::EndDisabled();
            row_note(tr("Only materials with a height map: the image shifts where the eye's ray meets the relief (rivets, ribs, panel seams); the outline stays flat."));
            group_row(tr("Depth for ReShade"), Load::none, Load::negligible);
            ImGui::Checkbox("##reshade_depth", &g.reshade_depth);
            row_note(tr("Keeps the scene depth to the end of the frame and, with anti-aliasing, adds a copy ReShade can take. In ReShade: RESHADE_DEPTH_INPUT_IS_REVERSED 1, RESHADE_DEPTH_MULTIPLIER 20 (see INSTALL.md)."));
            ImGui::EndTable();
        }
        hint(tr("The game reads these at its start; they are in the game's panel as well, and what is changed there shows here."));
    }
    ImGui::EndChild();
    if (g != before) viewer::save_graphics_settings(g, before);
}

namespace {
}

// The version, then the simulator's keys and mouse (the game's panel has the
// same in its Controls tab).
void Launcher::State::draw_info(const float height) {
    if (ImGui::BeginChild("##info", {0.0f, height}, panel_flags)) {
        ImGui::TextUnformatted(core::version_text().c_str());
        section_title(tr("Controls"));
        viewer::draw_controls_help();
    }
    ImGui::EndChild();
}

// The bottom bar of a game tab: what was chosen, and the button that starts
// it (Cancel while a network game is joining).
void Launcher::State::draw_bar(const float button_width, const float button_height, const float status_height) {
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const float bar_height = ImGui::GetContentRegionAvail().y - status_height;
    const float bar_top = ImGui::GetCursorPosY() + (std::max)(0.0f, (bar_height - button_height) * 0.5f);
    ImGui::SetCursorPosY(bar_top + (std::max)(0.0f, (button_height - 2.0f * line) * 0.5f));
    // The editors on the chosen route (docs/editor.md): left of Start, the
    // route all they need (no train, no scenario).
    const bool editors = tab == Tab::single && !(running() && joining());
    const float gap = ImGui::GetStyle().ItemSpacing.x, editor_width = button_width * 0.7f;
    const float buttons_left = ImGui::GetWindowContentRegionMax().x - button_width - (editors ? 2.0f * (gap + editor_width) : 0.0f);
    ImGui::PushTextWrapPos((std::max)(buttons_left - gap, ImGui::GetCursorPosX() + 1.0f));
    ImGui::BeginGroup();
    if (tab == Tab::network) {
        const auto server = address_text();
        const auto who = nick_text();
        ImGui::Text("%s  ·  %s", server.empty() ? tr("no server address") : server.c_str(), who.empty() ? tr("no nick") : who.c_str());
        disabled_note(tr("The route, the time and the train come from the server."));
    } else if (!ready()) {
        disabled_note(tr("Choose a route and a locomotive."));
    } else if (!consist_used()) {
        const auto what = situation >= 0 ? viewer::trf("situation %s", situations[static_cast<std::size_t>(situation)].c_str())
                                         : std::string(tr("no train"));
        ImGui::Text("%s  ·  %s", route_names[static_cast<std::size_t>(route)].c_str(), what.c_str());
        ImGui::TextDisabled("%02d:%02d  ·  %s  ·  %s", minutes / 60, minutes % 60, tr(season_names[season]), tr(weather_names[weather]));
    } else {
        ImGui::Text("%s  ·  %s", route_names[static_cast<std::size_t>(route)].c_str(), consists[static_cast<std::size_t>(consist)].c_str());
        const auto& shown = path < 0 || path >= static_cast<int>(paths.size())
                                ? std::string(tr("(the route's first path)"))
                                : (paths[static_cast<std::size_t>(path)].name.empty() ? paths[static_cast<std::size_t>(path)].file
                                                                                      : paths[static_cast<std::size_t>(path)].name);
        ImGui::TextDisabled("%s  ·  %02d:%02d  ·  %s  ·  %s", shown.c_str(), minutes / 60, minutes % 60, tr(season_names[season]),
                            tr(weather_names[weather]));
    }
    ImGui::EndGroup();
    ImGui::PopTextWrapPos();

    ImGui::SetCursorPos({ImGui::GetWindowContentRegionMax().x - button_width, bar_top});
    auto* large = viewer::large_font();
    if (large) ImGui::PushFont(large);
    if (running() && joining()) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.55f, 0.22f, 0.20f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.66f, 0.27f, 0.24f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.48f, 0.18f, 0.16f, 1.0f});
        if (ImGui::Button(tr("Cancel"), {button_width, button_height})) cancel();
        ImGui::PopStyleColor(3);
    } else {
        const bool busy = running();
        ImGui::BeginDisabled(busy || !ready_for(tab));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.97f, 0.98f, 0.99f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{1.0f, 1.0f, 1.0f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.86f, 0.88f, 0.92f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.075f, 0.082f, 0.098f, 1.0f});
        const char* label = busy ? tr("The game is running") : tab == Tab::network ? tr("Connect") : tr("Start");
        if (ImGui::Button(label, {button_width, button_height})) launch(tab);
        ImGui::PopStyleColor(4);
        ImGui::EndDisabled();
    }
    if (large) ImGui::PopFont();
    if (editors) {
        ImGui::BeginDisabled(running() || route < 0);
        ImGui::SetCursorPos({buttons_left, bar_top});
        if (ImGui::Button(tr("Consist editor"), {editor_width, button_height})) launch(Tab::single, Editor::consist);
        ImGui::SetCursorPos({buttons_left + editor_width + gap, bar_top});
        if (ImGui::Button(tr("Map editor"), {editor_width, button_height})) launch(Tab::single, Editor::map);
        ImGui::EndDisabled();
    }
}
#endif


Launcher::Launcher(std::filesystem::path exe_dir) : state_(std::make_unique<State>()) {
    state_->exe_dir = std::move(exe_dir);
    state_->image_dir = utf8(state_->exe_dir / "menu");
    state_->load_settings();
    // The site's account: the last token is checked on a worker, the hardware
    // id is read once for the login and the staff's ban decisions.
    state_->hardware = hardware_info();
    state_->start_ban_check();
    AccountUser cached;
    if (load_account(state_->account_token, cached)) {
        state_->account_name = cached.username;
        state_->account_email_text = cached.email;
        state_->account_role = cached.role;
        state_->account_position = cached.position;
        state_->start_account_validate();
    }
    state_->scan();
    // No RTS folder yet: the settings first, where it is given.
    if (!state_->vfs) {
        state_->page = State::Page::settings;
        state_->settings_section = 0;
    }
}

std::string Launcher::attach(const viewer::SceneGpu& gpu, viewer::ViewerCamera&) {
#ifdef OPENRTS_HAS_WGPU
    state_->backdrop.create(gpu.device, gpu.target_format);
#endif
#ifdef OPENRTS_HAS_IMGUI
    if (!state_->images) state_->images = std::make_unique<menu::ImageCache>();
    state_->images->set_device(gpu.device);
    state_->editor.attach(gpu);
    state_->scenario.set_content(state_->vfs, state_->root);
#endif
    return {};
}

void Launcher::detach() {
    state_->editor.detach();
    if (state_->images) state_->images->clear();
    state_->editor.detach();
#ifdef OPENRTS_HAS_WGPU
    state_->backdrop.release();
#endif
}

std::optional<SessionRequest> Launcher::take_session_request() {
    auto request = std::move(state_->pending_session);
    state_->pending_session.reset();
    return request;
}

void Launcher::session_finished(const std::string& note) {
    if (state_->host_room.active) state_->close_host_room(true);
    const bool networked = state_->network_game;
    state_->network_game = false;
    state_->net_step = NetStep::none;
    state_->page = state_->editor_session ? State::Page::editor
                    : networked                 ? State::Page::multiplayer
                                                : State::Page::home;
    if (state_->editor_session) {
        state_->editor_page = State::EditorPage::scenario;
        state_->scenario.open();
    }
    state_->editor_session = false;
    state_->session_note = note;
    state_->status = note;
    state_->scan();
    state_->load_graphics();
    state_->fps_limit = viewer::clamp_fps_limit(remembered_int("fps_limit", 0));
    state_->window_mode = viewer::parse_window_mode(remembered("window_mode").value_or("")).value_or(viewer::WindowMode::fullscreen);
}

void Launcher::session_failed(const std::string& error) {
    if (state_->host_room.active) state_->close_host_room(true);
    const bool networked = state_->network_game;
    state_->network_game = false;
    state_->net_step = NetStep::none;
    state_->page = state_->editor_session ? State::Page::editor
                    : networked                 ? State::Page::multiplayer
                                                : State::Page::solo;
    if (state_->editor_session) {
        state_->editor_page = State::EditorPage::scenario;
        state_->scenario.open();
    }
    state_->editor_session = false;
    state_->status = error;
    if (networked) state_->net_error = error;
}

void Launcher::show_home() {
    state_->page = State::Page::home;
}

void Launcher::open_embedded_settings() {
    // The full page is shared with the home menu, but the running game may
    // have changed its settings through the viewer since the last visit.
    auto& s = *state_;
    s.load_graphics();
    s.volume = std::clamp(remembered_float("volume", s.volume), 0.0f, 1.0f);
    s.sound = remembered_int("launcher_sound", s.sound ? 1 : 0) != 0;
    s.vsync = remembered_int("launcher_vsync", s.vsync ? 1 : 0) != 0;
    s.fps_limit = viewer::clamp_fps_limit(remembered_int("fps_limit", s.fps_limit));
    s.window_mode = viewer::parse_window_mode(remembered("window_mode").value_or("")).value_or(s.window_mode);
}

float Launcher::embedded_volume() const noexcept { return state_->volume; }

bool Launcher::draw_embedded_settings() {
    auto& s = *state_;
    s.embedded_settings = true;
    s.embedded_back = false;
    const auto volume_before = s.volume;
    const auto sound_before = s.sound;
    const auto vsync_before = s.vsync;
#ifdef OPENRTS_HAS_IMGUI
    // Use precisely the same style and face as Launcher::draw_overlay.
    // Without this scope the shared page inherited the old viewer widgets.
    {
        const MenuStyle style;
        auto* body = ui::body_font();
        if (body) ImGui::PushFont(body);
        s.draw_settings_page();
        if (body) ImGui::PopFont();
    }
#endif
    // Unlike the home page no new session is started here to save these keys.
    if (s.volume != volume_before) remember("volume", std::to_string(s.volume));
    if (s.sound != sound_before) remember("launcher_sound", s.sound ? "1" : "0");
    if (s.vsync != vsync_before) remember("launcher_vsync", s.vsync ? "1" : "0");
    s.embedded_settings = false;
    const bool back = s.embedded_back;
    s.embedded_back = false;
    return back;
}

std::string Launcher::command() const { return state_->command_line(Tab::single); }

std::string Launcher::network_command() const { return state_->command_line(Tab::network); }

void Launcher::show_tab(const std::string_view key) {
    for (int i = 0; i < tab_count; ++i) {
        if (key != tab_keys[i]) continue;
        state_->tab = static_cast<Tab>(i);
        state_->select_tab = true;
    }
    if (key == "single") state_->page = State::Page::solo;
    else if (key == "account") state_->page = State::Page::account;
    else if (key == "settings") state_->page = State::Page::settings;
    else if (key == "graphics") {
        state_->page = State::Page::settings;
        state_->settings_section = 1;
    } else if (key == "network") {
        state_->page = State::Page::multiplayer;
    } else if (key == "multiplayer") {
        state_->page = State::Page::multiplayer;
    } else if (key == "rooms") {
        state_->page = State::Page::multiplayer;
        state_->mp_tab = 1;
    } else if (key == "info") {
        state_->page = State::Page::settings;
        state_->settings_section = 2;
    } else if (key == "controls") {
        state_->page = State::Page::settings;
        state_->settings_section = 2;
    } else if (key == "sound") {
        state_->page = State::Page::settings;
        state_->settings_section = 3;
    } else if (key == "editor") {
        state_->open_editor();
    } else if (key == "scenarios") {
        state_->scenario.set_content(state_->vfs, state_->root);
        state_->editor_page = State::EditorPage::scenario;
        state_->scenario.open();
        state_->page = State::Page::editor;
    }
}

void Launcher::apply_window_options(viewer::WindowOptions& options) const {
    const auto& s = *state_;
    options.msaa = viewer::valid_msaa_samples(static_cast<int>(s.graphics.msaa));
    options.vsync = s.vsync;
    options.shading = s.graphics.experimental ? renderer::ShadingPath::experimental : renderer::ShadingPath::rts_compatible;
    options.hdr = s.graphics.hdr;
    options.pbr = s.graphics.pbr;
    options.fps_limit = s.fps_limit;
    options.window_mode = s.window_mode;
    options.sound_volume = s.volume;
}

std::string Launcher::summary() const {
    const auto& s = *state_;
    return "root " + utf8(s.root) + ": " + std::to_string(s.routes.size()) + " routes, " + std::to_string(s.consists.size()) +
           " consists" + (s.own_consists ? " (" + std::to_string(s.own_consists) + " of the route)" : "") + ", " + std::to_string(s.paths.size()) + " paths of the chosen route; tab " + tab_keys[static_cast<int>(s.tab)] +
           "; server " + s.address_text() + " as " + s.nick_text() + (s.status.empty() ? "" : " (" + s.status + ")");
}

Launcher::~Launcher() {
#ifdef _WIN32
    if (state_ && !state_->host_room.roomId.empty()) state_->close_host_room(true, true);
    if (state_->process) CloseHandle(state_->process);
#endif
}

std::optional<viewer::ScenePresence> Launcher::presence() const {
    if (state_->running()) return std::nullopt;
    return viewer::ScenePresence{.details = tr("In the menu")};
}

void Launcher::update(renderer::ModelRenderer& renderer, viewer::ViewerCamera& camera, const viewer::SceneClock&,
                      const viewer::SceneInput& input) {
    state_->poll();
    if (state_->page == State::Page::editor && state_->editor_page == State::EditorPage::consist)
        state_->editor.update(renderer, camera, input);
}

viewer::SceneEnvironment Launcher::environment() const {
    viewer::SceneEnvironment environment;
    if (state_->page == State::Page::editor && state_->editor_page == State::EditorPage::consist)
        environment.clear_colour = {0.16f, 0.18f, 0.22f, 1.0f};
    else
        environment.clear_colour = {0.10f, 0.11f, 0.13f, 1.0f};
    return environment;
}

void Launcher::draw_background(WGPURenderPassEncoder pass, const viewer::FrameView&) {
#ifdef OPENRTS_HAS_WGPU
    state_->backdrop.draw(pass, renderer::frame_linear());
#else
    (void)pass;
#endif
}

void Launcher::submit(renderer::ModelRenderer& renderer, const viewer::FrameView& frame) {
    if (state_->page == State::Page::editor && state_->editor_page == State::EditorPage::consist)
        state_->editor.submit(renderer, frame);
}

void Launcher::draw_overlay(const viewer::ViewerCamera&) const {
#ifdef OPENRTS_HAS_IMGUI
    auto& s = *state_;
    const auto& io = ImGui::GetIO();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(io.DisplaySize);
    constexpr auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                           ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.0f, 0.0f, 0.0f, 0.0f});
    ImGui::Begin("##launcher", nullptr, flags);

    {
    MenuStyle style;
    auto* body = ui::body_font();
    if (body) ImGui::PushFont(body);
    if (s.account_banned) {
        s.draw_ban();
    } else {
    switch (s.page) {
    case State::Page::home: s.draw_home(); break;
    case State::Page::solo: s.draw_solo(); break;
    case State::Page::settings: s.draw_settings_page(); break;
    case State::Page::account: s.draw_account(); break;
    case State::Page::soon: s.draw_soon(); break;
    case State::Page::multiplayer: s.draw_multiplayer(); break;
    case State::Page::editor: {
        if (s.editor_page == State::EditorPage::consist) {
            s.editor.draw();
            if (s.editor.take_back_request()) {
                s.page = State::Page::home;
                break;
            }
        } else {
            s.scenario.draw();
            if (s.scenario.take_back_request()) {
                s.page = State::Page::home;
                break;
            }
            if (auto play = s.scenario.take_play_request()) {
                SessionRequest request;
                request.root = s.root;
                request.route = std::move(play->route);
                request.activity = std::move(play->activity);
                if (!play->overlay.empty()) request.mounts.push_back(std::move(play->overlay));
                request.minutes = play->minutes;
                request.season = play->season;
                request.weather = play->weather;
                request.start_view = 1;
                request.title = request.activity;
                s.pending_session = request;
                s.editor_session = true;
            }
        }
        // The editor's other half: the consist editor and the scenario
        // editor are two pages of the same "Редактор" card.  The switch sits
        // in the header next to the title, as one segmented control.
        const bool consist_page = s.editor_page == State::EditorPage::consist;
        const std::string title = consist_page ? "Редактор составов" : "Редактор сценариев";
        const float tabs_x = 74.0f + label_size(ui::heading_font(), 29.0f, title).x + 28.0f;
        const Rect tabs{{tabs_x, 23.0f}, {tabs_x + 196.0f, 57.0f}};
        float hovers[2] = {s.editor_switch_hover, s.editor_switch_hover2};
        const int tab = header_tabs(ImGui::GetWindowDrawList(), "##editor_tabs", tabs, "Составы", "Сценарии",
                                    consist_page ? 0 : 1, hovers);
        s.editor_switch_hover = hovers[0];
        s.editor_switch_hover2 = hovers[1];
        if (tab == 0 && !consist_page) {
            s.editor_page = State::EditorPage::consist;
            s.editor.open();
        } else if (tab == 1 && consist_page) {
            s.editor_page = State::EditorPage::scenario;
            s.scenario.set_content(s.vfs, s.root);
            s.scenario.open();
        }
        break;
    }
    }
    }
    if (body) ImGui::PopFont();
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
#endif
}

} // namespace openrts::game

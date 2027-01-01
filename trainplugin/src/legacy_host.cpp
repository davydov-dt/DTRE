// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/trainplugin/legacy_host.hpp>

#include <openrts/core/installation.hpp>
#include <openrts/core/profile.hpp>
#include <openrts/dllhost/protocol.hpp>

#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <vector>

#include <openrts/core/user_data.hpp>

namespace openrts::trainplugin {

using namespace dllhost;

namespace {

// The host's own log beside the settings (%LOCALAPPDATA%\openRTS\dllhost.log):
// which executable was started and why it did not come up. The game is a GUI
// program, its stderr goes nowhere (testers' report, 2026-11-24).
void host_log(const std::string& text) {
#ifdef _WIN32
    wchar_t local[MAX_PATH * 2]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, static_cast<DWORD>(sizeof(local) / sizeof(local[0])));
    std::filesystem::path directory =
        length > 0 && length < sizeof(local) / sizeof(local[0]) ? std::filesystem::path(local) : std::filesystem::temp_directory_path();
    directory /= L"openRTS";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    std::ofstream out(directory / L"dllhost.log", std::ios::app);
    if (out) out << text << '\n';
#else
    (void)text;
#endif
}

} // namespace

std::u16string utf8_to_utf16(std::string_view s) {
    std::u16string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::uint32_t code = c;
        std::size_t n = 1;
        if (c >= 0xF0 && i + 3 < s.size()) {
            code = ((c & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) | ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu);
            n = 4;
        } else if (c >= 0xE0 && i + 2 < s.size()) {
            code = ((c & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu);
            n = 3;
        } else if (c >= 0xC0 && i + 1 < s.size()) {
            code = ((c & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu);
            n = 2;
        }
        i += n;
        if (code >= 0x10000) {
            code -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (code >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (code & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(code));
        }
    }
    return out;
}

std::string utf16_to_utf8(std::u16string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        std::uint32_t code = s[i];
        if (code >= 0xD800 && code <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            code = 0x10000 + ((code - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            ++i;
        }
        if (code < 0x80) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }
    return out;
}

std::string LegacyHost::take_messages() { return std::exchange(messages_, {}); }

#ifdef _WIN32

// The 32-bit host embedded in the game's resource 101 (CMakeLists.txt). A
// 64-bit process cannot load the old x86 locomotive DLLs, so the host is
// extracted once and run as a child; the shipped game stays one file.
std::filesystem::path embedded_dllhost() {
    const auto module = GetModuleHandleW(nullptr);
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
    if (!resource) return {};
    const auto size = SizeofResource(module, resource);
    const auto loaded = LoadResource(module, resource);
    const auto* bytes = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
    if (!bytes || size == 0) return {};

    wchar_t local[MAX_PATH * 2]{};
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, static_cast<DWORD>(std::size(local)));
    std::filesystem::path directory =
        length > 0 && length < std::size(local) ? std::filesystem::path(local) : std::filesystem::temp_directory_path();
    directory /= L"openRTS";
    directory /= L"dllhost";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    // The protocol version in the name: a new build with a new layout never
    // reuses an old extracted host of the same size.
    const auto file = directory / (L"openrts-dllhost32-p" + std::to_wstring(dllhost::protocol_version) + L"-" + std::to_wstring(size) + L".exe");
    if (std::filesystem::is_regular_file(file, ec) && std::filesystem::file_size(file, ec) == size) return file;

    const HANDLE output = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) return {};
    DWORD written = 0;
    const bool ok = WriteFile(output, bytes, size, &written, nullptr) && written == size;
    CloseHandle(output);
    if (!ok) {
        std::filesystem::remove(file, ec);
        return {};
    }
    return file;
}

std::filesystem::path LegacyHost::default_executable(const bool bits64) {
    wchar_t buffer[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    std::filesystem::path self(std::wstring(buffer, n));
    const auto beside = self.parent_path() / (bits64 ? L"openrts-dllhost64.exe" : L"openrts-dllhost32.exe");
    std::error_code ec;
    if (std::filesystem::is_regular_file(beside, ec)) return beside;
    // The 32-bit host is embedded; the 64-bit one ships beside the program.
    if (!bits64) {
        if (const auto embedded = embedded_dllhost(); !embedded.empty()) return embedded;
    }
    return beside;
}

// The old RTS DLLs import bass.dll and the Borland runtime from the folder
// rts1.exe runs in; the game may run from a build tree and the host from
// %LOCALAPPDATA%, so the host cannot rely on its own directory. Look beside
// the running program first (a portable install), then the content root and
// its RTS subfolder.
std::filesystem::path legacy_program_folder(const std::filesystem::path& installation_root) {
    std::vector<std::filesystem::path> candidates;
    auto add = [&candidates](std::filesystem::path candidate) {
        if (candidate.empty()) return;
        for (const auto& c : candidates) {
            if (c == candidate) return;
        }
        candidates.push_back(std::move(candidate));
    };
    const auto program = core::program_directory();
    add(program);
    add(installation_root);
    if (!program.empty()) add(program.parent_path() / L"RTS");
    if (!installation_root.empty()) add(installation_root / L"RTS");

    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate / L"rts1.exe", ec)) return candidate;
    }
    // A content root whose RTS is installed elsewhere may still carry the
    // runtime DLLs on its own.
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate / L"bass.dll", ec) ||
            std::filesystem::is_regular_file(candidate / L"CC3260MT.DLL", ec)) {
            return candidate;
        }
    }
    if (!installation_root.empty()) return installation_root;
    return program;
}

std::unique_ptr<LegacyHost> LegacyHost::start(std::string* error, const std::filesystem::path& executable,
                                              const std::filesystem::path& working_folder) {
    auto fail = [&](const std::string& why) -> std::unique_ptr<LegacyHost> {
        host_log("fail: " + why);
        if (error) *error = why;
        return nullptr;
    };
    std::error_code ec;
    const auto exe = std::filesystem::absolute(executable.empty() ? default_executable() : executable, ec);
    const auto stem = exe.stem().u8string();
    const std::string name_text(stem.begin(), stem.end());
    host_log("start: " + exe.string());
    if (!std::filesystem::exists(exe, ec)) return fail(name_text + ".exe not found: " + exe.string());

    static std::atomic<unsigned> counter{0};
    const std::wstring name = L"Local\\openrts-dllhost-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                              std::to_wstring(counter++);
    std::unique_ptr<LegacyHost> host(new LegacyHost());
    host->name_ = name_text;
    host->mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, shared_size, name.c_str());
    if (!host->mapping_) return fail("CreateFileMapping failed");
    host->view_ = static_cast<std::uint8_t*>(MapViewOfFile(host->mapping_, FILE_MAP_ALL_ACCESS, 0, 0, shared_size));
    host->request_ = CreateEventW(nullptr, FALSE, FALSE, (name + L".req").c_str());
    host->reply_ = CreateEventW(nullptr, FALSE, FALSE, (name + L".rep").c_str());
    if (!host->view_ || !host->request_ || !host->reply_) return fail("shared memory setup failed");

    const std::wstring command = L"\"" + exe.wstring() + L"\" --serve " + name + L" --parent " +
                                 std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // The DLLs name some of the installation's files from RTS's program
    // folder, RTS's current directory ("../USAVPP_ROUTES", "../RTS_TAPES").
    // The host started in the game's: the EP20's autopilot found no lines
    // there and its library crashed at the "1" of its menu (testers
    // 2026-12-27). A folder that cannot be entered: the game's, as before.
    const auto launch = [&](const std::wstring& folder) {
        std::wstring line = command; // CreateProcessW may write in it
        return CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                              folder.empty() ? nullptr : folder.c_str(), &si, &pi) != FALSE;
    };
    const std::wstring folder = working_folder.wstring();
    if (!launch(folder) && (folder.empty() || !launch({}))) {
        return fail("cannot start " + name_text + ".exe (error " + std::to_string(GetLastError()) + ")");
    }
    CloseHandle(pi.hThread);
    host->process_ = pi.hProcess;
    host->alive_ = true;

    std::uint32_t version = 0, input_size = 0, output_size = 0, switch_size = 0, display_size = 0, signal_size = 0,
                  limit_size = 0;
    const bool ok = host->call(
        Command::hello, [](Writer&) {},
        [&](Reader& r) {
            version = r.get<std::uint32_t>();
            input_size = r.get<std::uint32_t>();
            output_size = r.get<std::uint32_t>();
            switch_size = r.get<std::uint32_t>();
            display_size = r.get<std::uint32_t>();
            signal_size = r.get<std::uint32_t>();
            limit_size = r.get<std::uint32_t>();
        },
        10000);
    if (!ok) return fail("dllhost: " + host->error_);
    if (version != protocol_version || input_size != sizeof(CarInput) || output_size != sizeof(EngineOutput) ||
        switch_size != sizeof(SwitchState) || display_size != sizeof(DisplayState) ||
        signal_size != sizeof(SignalInput) || limit_size != sizeof(SpeedLimitInput)) {
        host->kill("protocol layout differs between the game and " + name_text + ".exe (rebuild both)");
        return fail(host->error_);
    }
    host_log("hello: protocol " + std::to_string(version) + ", layout ok");
    return host;
}

LegacyHost::~LegacyHost() {
    if (alive_) {
        call(Command::shutdown, [](Writer&) {}, [](Reader&) {}, 2000);
        if (process_ && WaitForSingleObject(process_, 2000) == WAIT_TIMEOUT) TerminateProcess(process_, 1);
    }
    if (view_) UnmapViewOfFile(view_);
    for (void* h : {mapping_, request_, reply_, process_})
        if (h) CloseHandle(h);
}

void LegacyHost::kill(const std::string& reason) {
    error_ = reason;
    alive_ = false;
    if (process_) TerminateProcess(process_, 1);
}

namespace {

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>((std::max)(size, 0)), '\0');
    if (size > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring window_text(HWND window) {
    wchar_t text[512]{};
    const int n = GetWindowTextW(window, text, static_cast<int>(std::size(text)));
    return std::wstring(text, static_cast<std::size_t>((std::max)(n, 0)));
}

} // namespace

// A host that did not answer (2026-12-12: a locomotive's DLL stopped twice
// in a network game, right after a switch): before it is killed,
// its windows (a DLL's message box waits for a click no one can give: its
// title and text) and a dump of it (its threads' stacks) in the user's
// folder, dllhost-hangs (the newest 5 kept), to find where it waits.
std::string LegacyHost::describe_hang() const {
    if (!process_) return {};
    const DWORD pid = GetProcessId(process_);
    struct Found {
        DWORD pid;
        std::vector<std::string> windows;
    } found{pid, {}};
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto& f = *reinterpret_cast<Found*>(data);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner != f.pid || f.windows.size() >= 4) return TRUE;
            std::wstring text = L"\"" + window_text(window) + L"\"";
            EnumChildWindows(
                window,
                [](HWND child, LPARAM out) -> BOOL {
                    auto& line = *reinterpret_cast<std::wstring*>(out);
                    const auto t = window_text(child);
                    if (!t.empty() && line.size() < 600) line += L" | " + t;
                    return TRUE;
                },
                reinterpret_cast<LPARAM>(&text));
            for (auto& c : text)
                if (c == L'\r' || c == L'\n') c = L' ';
            f.windows.push_back(narrow(text.substr(0, 600)) + (IsWindowVisible(window) ? "" : " (hidden)"));
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    std::string out;
    for (const auto& w : found.windows) out += "; its window: " + w;

    std::error_code ec;
    const auto folder = core::find_user_data_directory() / L"dllhost-hangs";
    std::filesystem::create_directories(folder, ec);
    // The newest 5 kept.
    std::vector<std::filesystem::path> old;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
        if (entry.path().extension() == L".dmp") old.push_back(entry.path());
    std::sort(old.begin(), old.end());
    while (old.size() >= 5) {
        std::filesystem::remove(old.front(), ec);
        old.erase(old.begin());
    }
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
    localtime_s(&local, &now);
    wchar_t stamp[32]{};
    wcsftime(stamp, std::size(stamp), L"%Y%m%d-%H%M%S", &local);
    const auto path = folder / (std::wstring(L"dllhost-") + stamp + L".dmp");
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
        const BOOL ok = MiniDumpWriteDump(process_, pid, file, type, nullptr, nullptr, nullptr);
        CloseHandle(file);
        if (ok) {
            const auto text = path.u8string();
            out += "; its dump: " + std::string(text.begin(), text.end());
        } else {
            std::filesystem::remove(path, ec);
        }
    }
    return out;
}

double LegacyHost::busy_seconds() const {
    return busy_ ? std::chrono::duration<double>(std::chrono::steady_clock::now() - busy_since_).count() : 0.0;
}

template <class Write, class Read>
bool LegacyHost::call(Command command, Write&& write, Read&& read, std::uint32_t timeout_ms) {
    if (!alive_) return false;
    // Still busy with a call that outran its time: its late answer taken
    // (dropped, its messages kept), or nothing sent until it comes.
    if (busy_) {
        HANDLE late[2] = {reply_, process_};
        const DWORD r = WaitForMultipleObjects(2, late, FALSE, 0);
        if (r == WAIT_OBJECT_0 + 1) {
            DWORD code = 0;
            GetExitCodeProcess(process_, &code);
            alive_ = false;
            busy_ = false;
            error_ = name_ + " ended (exit code " + std::to_string(code) + ")";
            return false;
        }
        if (r != WAIT_OBJECT_0) {
            if (busy_seconds() * 1000.0 >= busy_limit_ms) {
                busy_ = false;
                kill(name_ + " did not answer in " + std::to_string(busy_limit_ms / 1000) + " s (a DLL hung?)" + describe_hang());
            }
            return false;
        }
        busy_ = false;
        const auto* late_header = reinterpret_cast<const Header*>(view_);
        std::size_t n = 0;
        while (n < std::size(late_header->message) && late_header->message[n]) ++n;
        if (n) messages_ += utf16_to_utf8({late_header->message, n});
    }
    core::SequentialZone part;
    part.open("DLL: write the request");
    auto* header = reinterpret_cast<Header*>(view_);
    std::uint8_t* payload = view_ + payload_offset;
    Writer w(payload, payload_capacity);
    write(w);
    if (w.overflow()) {
        error_ = "request too large";
        return false;
    }
    header->magic = protocol_magic;
    header->version = protocol_version;
    header->command = static_cast<std::uint32_t>(command);
    header->status = 0;
    header->request_size = w.size();
    header->reply_size = 0;
    header->sequence = ++sequence_;
    header->message[0] = 0;
    // The host's own time (the DLLs' calls) and two thread switches.
    part.open("DLL: waiting for the host");
    SetEvent(request_);
    HANDLE waits[2] = {reply_, process_};
    const DWORD r = WaitForMultipleObjects(2, waits, FALSE, timeout_ms);
    part.open("DLL: read the reply");
    if (r == WAIT_OBJECT_0 + 1) {
        DWORD code = 0;
        GetExitCodeProcess(process_, &code);
        alive_ = false;
        error_ = command == Command::shutdown ? std::string{} : name_ + " ended (exit code " + std::to_string(code) + ")";
        return command == Command::shutdown;
    }
    if (r != WAIT_OBJECT_0) {
        if (command == Command::shutdown) {
            kill(name_ + " did not answer in " + std::to_string(timeout_ms) + " ms (a DLL hung?)");
            return false;
        }
        // Busy, not dead: its answer may come yet (busy()).
        busy_ = true;
        busy_since_ = std::chrono::steady_clock::now() - std::chrono::milliseconds(timeout_ms);
        return false;
    }
    std::size_t n = 0;
    while (n < std::size(header->message) && header->message[n]) ++n;
    if (n) messages_ += utf16_to_utf8({header->message, n});
    Reader rd(payload, (std::min)(header->reply_size, payload_capacity));
    read(rd);
    if (header->status != 0) {
        error_ = "host status " + std::to_string(header->status);
        return false;
    }
    if (rd.failed()) {
        error_ = "malformed reply";
        return false;
    }
    return true;
}

#else

std::filesystem::path LegacyHost::default_executable(bool) { return {}; }
std::filesystem::path legacy_program_folder(const std::filesystem::path& installation_root) { return installation_root; }
std::string LegacyHost::describe_hang() const { return {}; }
double LegacyHost::busy_seconds() const { return 0.0; }
std::unique_ptr<LegacyHost> LegacyHost::start(std::string* error, const std::filesystem::path&, const std::filesystem::path&) {
    if (error) *error = "legacy RTS DLLs need Windows";
    return nullptr;
}
LegacyHost::~LegacyHost() = default;
void LegacyHost::kill(const std::string& reason) { error_ = reason; }
template <class Write, class Read>
bool LegacyHost::call(Command, Write&&, Read&&, std::uint32_t) {
    return false;
}

#endif

bool LegacyHost::setup(const SetupRequest& request, std::vector<ModuleReport>& modules) {
    return call(
        Command::setup, [&](Writer& w) { write(w, request); }, [&](Reader& r) { read_list(r, modules); }, 20000);
}

bool LegacyHost::enter(const EnterRequest& request, StepReply& reply) {
    return call(
        Command::enter, [&](Writer& w) { write(w, request); }, [&](Reader& r) { read(r, reply); }, 20000);
}

bool LegacyHost::reconsist(const ReconsistRequest& request, StepReply& reply) {
    return call(
        Command::reconsist, [&](Writer& w) { write(w, request); }, [&](Reader& r) { read(r, reply); }, 20000);
}

bool LegacyHost::save_state(std::vector<CarDllState>& states) {
    return call(
        Command::save_state, [](Writer&) {}, [&](Reader& r) { read_list(r, states); }, 20000);
}

bool LegacyHost::restore_state(const std::vector<CarDllState>& states, StepReply& reply) {
    return call(
        Command::restore_state, [&](Writer& w) { write_list(w, states); }, [&](Reader& r) { read(r, reply); }, 20000);
}

bool LegacyHost::step(const StepRequest& request, StepReply& reply) {
    return call(
        Command::step, [&](Writer& w) { write(w, request); }, [&](Reader& r) { read(r, reply); }, step_timeout_);
}

bool LegacyHost::can_switch(const CanSwitchRequest& request, bool& allowed) {
    return call(
        Command::can_switch, [&](Writer& w) { w.put(request); },
        [&](Reader& r) { allowed = r.get<std::uint8_t>() != 0; }, step_timeout_);
}

bool LegacyHost::drag_switch(const DragSwitchRequest& request, bool& moved, SwitchState& state) {
    return call(
        Command::drag_switch, [&](Writer& w) { w.put(request); },
        [&](Reader& r) {
            moved = r.get<std::uint8_t>() != 0;
            state = r.get<SwitchState>();
        },
        step_timeout_);
}

} // namespace openrts::trainplugin

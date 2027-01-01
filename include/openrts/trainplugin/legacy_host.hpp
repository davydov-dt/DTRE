// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The game side of openrts-dllhost32.exe (openrts-dllhost64.exe for 64-bit
// builds of the DLLs): starts the host process for one consist and exchanges messages with it over shared memory
// (include/openrts/dllhost/protocol.hpp, docs/train-dll.md). Windows only;
// elsewhere start() fails.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <openrts/dllhost/protocol.hpp>

namespace openrts::trainplugin {

class LegacyHost {
public:
    // Starts the host (`executable`, or openrts-dllhost32.exe next to the
    // running program) and checks the protocol. nullptr with `error` set
    // when it cannot run. `working_folder`: the DLLs' current directory
    // (dll_working_folder); empty, or not there: the game's.
    [[nodiscard]] static std::unique_ptr<LegacyHost> start(std::string* error,
                                                           const std::filesystem::path& executable = {},
                                                           const std::filesystem::path& working_folder = {});
    // openrts-dllhost32.exe next to the running program, or with `bits64`
    // openrts-dllhost64.exe.
    [[nodiscard]] static std::filesystem::path default_executable(bool bits64 = false);
    ~LegacyHost();
    LegacyHost(const LegacyHost&) = delete;
    LegacyHost& operator=(const LegacyHost&) = delete;

    bool setup(const dllhost::SetupRequest& request, std::vector<dllhost::ModuleReport>& modules);
    bool enter(const dllhost::EnterRequest& request, dllhost::StepReply& reply);
    bool reconsist(const dllhost::ReconsistRequest& request, dllhost::StepReply& reply);
    // A saved game: every locomotive's DLL state, and that put back.
    bool save_state(std::vector<dllhost::CarDllState>& states);
    bool restore_state(const std::vector<dllhost::CarDllState>& states, dllhost::StepReply& reply);
    bool step(const dllhost::StepRequest& request, dllhost::StepReply& reply);
    bool can_switch(const dllhost::CanSwitchRequest& request, bool& allowed);
    bool drag_switch(const dllhost::DragSwitchRequest& request, bool& moved, dllhost::SwitchState& state);

    // False after the host crashed, hung or refused the protocol.
    [[nodiscard]] bool alive() const noexcept { return alive_; }
    // A call that outran its time (2026-12-12, a network game: a cab radio
    // opened an internet stream inside a switch's call, the DLL waiting up
    // to 5 s for the server): the host is not killed; every call returns false at once
    // (the game goes on with the DLLs' last outputs) until its late answer
    // comes, which is dropped, its messages kept. Killed with no answer for
    // busy_limit_ms. busy_seconds: how long it has been busy.
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] double busy_seconds() const;
    static constexpr std::uint32_t busy_limit_ms = 30000;
    [[nodiscard]] const std::string& error() const noexcept { return error_; }
    // A host that did not answer: its windows' texts and where its dump went.
    [[nodiscard]] std::string describe_hang() const;
    // Lines the host logged (DLL failures, warnings), UTF-8; cleared.
    [[nodiscard]] std::string take_messages();
    // Milliseconds a step may take before the host counts as hung.
    void set_step_timeout(std::uint32_t ms) noexcept { step_timeout_ = ms; }

private:
    LegacyHost() = default;
    template <class Write, class Read>
    bool call(dllhost::Command command, Write&& write, Read&& read, std::uint32_t timeout_ms);
    void kill(const std::string& reason);

    void* mapping_ = nullptr;
    std::uint8_t* view_ = nullptr;
    void* request_ = nullptr;
    void* reply_ = nullptr;
    void* process_ = nullptr;
    std::uint32_t sequence_ = 0;
    std::uint32_t step_timeout_ = 3000;
    bool alive_ = false;
    bool busy_ = false;
    std::chrono::steady_clock::time_point busy_since_{};
    std::string name_ = "openrts-dllhost32"; // the executable's name, for messages
    std::string error_;
    std::string messages_;
};

[[nodiscard]] std::u16string utf8_to_utf16(std::string_view utf8);
[[nodiscard]] std::string utf16_to_utf8(std::u16string_view utf16);

// The folder RTS's program and the runtime DLLs some legacy train DLLs import
// (bass.dll, CC3260MT.DLL) live in: the running program's folder, the
// installation root or its RTS subfolder, the first with rts1.exe, else the
// first with those DLLs, else the installation root. SetDllDirectoryW gets
// this: a host started from %LOCALAPPDATA% cannot find them by itself.
[[nodiscard]] std::filesystem::path legacy_program_folder(const std::filesystem::path& installation_root);

} // namespace openrts::trainplugin

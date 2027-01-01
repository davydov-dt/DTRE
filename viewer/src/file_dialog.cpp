// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "file_dialog.hpp"

#include <atomic>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shobjidl.h>
#endif

namespace openrts::viewer {

namespace {

std::atomic<bool> dialog_open{false};

#ifdef _WIN32
// Explorer's dialogs want a thread in a single-threaded apartment of COM. The
// window's thread has COM multi-threaded once the sound is on (miniaudio),
// and there the dialog, made on a thread of the system's, waits for its owner
// window while the owner's thread waits for the dialog: neither comes back (a
// tester, 2026-12-29). So it runs on a thread of its own, and this one goes on
// with its messages till it closes. `work` gets the owner.
template <typename Work>
void on_own_thread(Work&& work) {
    const HWND owner = GetActiveWindow();
    dialog_open = true;
    std::thread worker([&] {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        work(owner);
        if (SUCCEEDED(init)) CoUninitialize();
    });
    const HANDLE thread = worker.native_handle();
    bool quit = false;
    int quit_code = 0;
    while (MsgWaitForMultipleObjectsEx(1, &thread, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                quit = true;
                quit_code = static_cast<int>(message.wParam);
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    worker.join();
    dialog_open = false;
    if (quit) PostQuitMessage(quit_code);
}

// What the dialog was closed with: one path, or (several) their folder and
// their names, each with its zero; empty: cancelled.
std::wstring open_dialog(const std::filesystem::path& folder, const std::wstring_view description, const std::wstring_view pattern, const DWORD more_flags,
                         const std::size_t room) {
    // Filter: "description\0pattern\0All files\0*.*\0\0".
    std::wstring filter(description);
    filter.push_back(L'\0');
    filter.append(pattern);
    filter.push_back(L'\0');
    filter.append(L"All files");
    filter.push_back(L'\0');
    filter.append(L"*.*");
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    std::vector<wchar_t> file(room, L'\0');
    const std::wstring initial = folder.wstring();
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter = filter.c_str();
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = static_cast<DWORD>(file.size());
    dialog.lpstrInitialDir = initial.empty() ? nullptr : initial.c_str();
    // OFN_NOCHANGEDIR: the viewer keeps paths relative to its working directory.
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | more_flags;
    bool chosen = false;
    on_own_thread([&](const HWND owner) {
        dialog.hwndOwner = owner;
        chosen = GetOpenFileNameW(&dialog) != FALSE;
    });
    if (!chosen) return {};
    return {file.begin(), file.end()};
}
#endif

} // namespace

bool system_dialog_open() noexcept { return dialog_open; }

std::optional<std::filesystem::path> open_file_dialog(const std::filesystem::path& folder, const std::wstring_view description,
                                                      const std::wstring_view pattern) {
#ifdef _WIN32
    const auto chosen = open_dialog(folder, description, pattern, 0, 32768);
    if (chosen.empty()) return std::nullopt;
    return std::filesystem::path(chosen.c_str());
#else
    (void)folder;
    (void)description;
    (void)pattern;
    return std::nullopt;
#endif
}

std::vector<std::filesystem::path> open_files_dialog(const std::filesystem::path& folder, const std::wstring_view description,
                                                     const std::wstring_view pattern) {
    std::vector<std::filesystem::path> out;
#ifdef _WIN32
    const auto chosen = open_dialog(folder, description, pattern, OFN_ALLOWMULTISELECT, 1 << 19);
    std::vector<std::wstring_view> parts;
    for (std::size_t at = 0; at < chosen.size() && chosen[at] != L'\0'; at += parts.back().size() + 1) parts.push_back(chosen.c_str() + at);
    if (parts.size() == 1) out.emplace_back(parts.front());
    for (std::size_t i = 1; i < parts.size(); ++i) out.push_back(std::filesystem::path(parts.front()) / parts[i]);
#else
    (void)folder;
    (void)description;
    (void)pattern;
#endif
    return out;
}

std::optional<std::filesystem::path> open_folder_dialog(const std::filesystem::path& folder, const std::wstring_view title) {
#ifdef _WIN32
    // The Vista dialog in folder mode.
    std::optional<std::filesystem::path> result;
    on_own_thread([&](const HWND owner) {
        IFileOpenDialog* dialog = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
        DWORD options = 0;
        if (SUCCEEDED(dialog->GetOptions(&options)))
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
        if (!title.empty()) dialog->SetTitle(std::wstring(title).c_str());
        std::error_code error;
        if (!folder.empty() && std::filesystem::is_directory(folder, error)) {
            IShellItem* start = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(folder.wstring().c_str(), nullptr, IID_PPV_ARGS(&start)))) {
                dialog->SetFolder(start);
                start->Release();
            }
        }
        if (SUCCEEDED(dialog->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    result = std::filesystem::path(path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dialog->Release();
    });
    return result;
#else
    (void)folder;
    (void)title;
    return std::nullopt;
#endif
}

} // namespace openrts::viewer

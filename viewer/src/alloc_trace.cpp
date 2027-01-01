// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// What holds the memory at its peak (OPENRTS_ALLOC_TRACE=<file>; Windows,
// docs/profiling.md). Every allocation of 64 KB or more made through
// operator new is kept with the stack that made it. A thread sums them by
// stack twice a second; at each new peak (128 MB above the last) it writes
// the stacks holding the most to <file>, their functions named from the .pdb
// beside the program, and every second a line to <file>.series: the time,
// the bytes kept, the process's private bytes. Without the variable
// operator new is malloc, as the C++ runtime's own.
//
// 2026-12-15: a route's first load on 2 logical processors took 10-15 GB
// for half a minute (the FX lab's bench), in the game 2-3 GB.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h.
#include <dbghelp.h>
#include <malloc.h>
#include <psapi.h>

#include <atomic>
#include <cstdio>
#include <cstring>

namespace {

constexpr std::size_t min_bytes = 64 * 1024;
constexpr std::size_t slot_count = std::size_t{1} << 21; // allocations kept at once
constexpr std::size_t slot_mask = slot_count - 1;
constexpr std::size_t stack_count = std::size_t{1} << 16;
constexpr std::size_t stack_mask = stack_count - 1;
constexpr int frame_count = 24;
constexpr int report_stacks = 30;

struct Slot {
    void* pointer;
    std::size_t bytes;
    std::uint32_t stack;
};
struct Stack {
    ULONG hash;
    USHORT depth; // 0: free
    void* frames[frame_count];
};

INIT_ONCE once = INIT_ONCE_STATIC_INIT;
std::atomic<bool> tracing{false};
SRWLOCK lock = SRWLOCK_INIT;
Slot* slots = nullptr;   // pointer -> its bytes and stack (open addressing)
Stack* stacks = nullptr; // by the stack's hash
std::uint64_t kept_bytes = 0;
std::size_t kept_count = 0;
bool full = false; // the tables full: no more kept (said in the report)
wchar_t report_path[MAX_PATH];
wchar_t series_path[MAX_PATH + 8];

std::size_t slot_of(const void* pointer) noexcept {
    auto value = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(pointer));
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdull;
    value ^= value >> 33;
    return static_cast<std::size_t>(value) & slot_mask;
}

void keep(void* pointer, const std::size_t bytes) noexcept {
    void* frames[frame_count];
    ULONG hash = 0;
    const USHORT depth = RtlCaptureStackBackTrace(2, frame_count, frames, &hash);
    AcquireSRWLockExclusive(&lock);
    if (full || kept_count >= slot_count / 4 * 3) {
        full = true;
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    std::size_t s = hash & stack_mask;
    std::size_t probes = 0;
    for (; probes < stack_count; ++probes, s = (s + 1) & stack_mask) {
        Stack& stack = stacks[s];
        if (stack.depth == 0) {
            stack.hash = hash;
            stack.depth = depth > 0 ? depth : 1;
            std::memcpy(stack.frames, frames, sizeof(void*) * depth);
            break;
        }
        if (stack.hash == hash && stack.depth == (depth > 0 ? depth : 1) && std::memcmp(stack.frames, frames, sizeof(void*) * depth) == 0) break;
    }
    if (probes == stack_count) {
        full = true;
        ReleaseSRWLockExclusive(&lock);
        return;
    }
    std::size_t i = slot_of(pointer);
    while (slots[i].pointer) i = (i + 1) & slot_mask;
    slots[i] = Slot{pointer, bytes, static_cast<std::uint32_t>(s)};
    kept_bytes += bytes;
    ++kept_count;
    ReleaseSRWLockExclusive(&lock);
}

void drop(void* pointer) noexcept {
    AcquireSRWLockExclusive(&lock);
    std::size_t i = slot_of(pointer);
    while (slots[i].pointer && slots[i].pointer != pointer) i = (i + 1) & slot_mask;
    if (slots[i].pointer == pointer) {
        kept_bytes -= slots[i].bytes;
        --kept_count;
        // Backward shift: the slots after it that would not be found past
        // the hole move into it.
        std::size_t j = i;
        for (;;) {
            j = (j + 1) & slot_mask;
            if (!slots[j].pointer) break;
            const std::size_t home = slot_of(slots[j].pointer);
            const bool stays = i <= j ? (i < home && home <= j) : (i < home || home <= j);
            if (stays) continue;
            slots[i] = slots[j];
            i = j;
        }
        slots[i].pointer = nullptr;
    }
    ReleaseSRWLockExclusive(&lock);
}

std::uint64_t private_bytes() noexcept {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof counters;
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters)) return 0;
    return counters.PrivateUsage;
}

std::uint64_t by_stack[stack_count];
std::uint32_t count_by_stack[stack_count];

void write_report(const HANDLE process, const double seconds) noexcept {
    // The top stacks by bytes (a few hundred at most hold anything).
    std::uint32_t top[report_stacks];
    int shown = 0;
    for (std::size_t s = 0; s < stack_count; ++s) {
        if (by_stack[s] == 0) continue;
        int at = shown < report_stacks ? shown++ : report_stacks;
        if (at == report_stacks && by_stack[s] <= by_stack[top[report_stacks - 1]]) continue;
        if (at == report_stacks) at = report_stacks - 1;
        while (at > 0 && by_stack[top[at - 1]] < by_stack[s]) {
            top[at] = top[at - 1];
            --at;
        }
        top[at] = static_cast<std::uint32_t>(s);
    }
    FILE* file = nullptr;
    if (_wfopen_s(&file, report_path, L"w") != 0 || !file) return;
    std::uint64_t total = 0;
    std::size_t count = 0;
    for (std::size_t s = 0; s < stack_count; ++s) {
        total += by_stack[s];
        count += count_by_stack[s];
    }
    std::fprintf(file, "alloc trace at %.1f s: %llu MB in %zu allocations of %zu KB or more; private %llu MB%s\n\n", seconds,
                 static_cast<unsigned long long>(total >> 20), count, min_bytes / 1024,
                 static_cast<unsigned long long>(private_bytes() >> 20), full ? " (tables full: later ones not kept)" : "");
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    for (int t = 0; t < shown; ++t) {
        const Stack& stack = stacks[top[t]];
        std::fprintf(file, "%llu MB in %u:\n", static_cast<unsigned long long>(by_stack[top[t]] >> 20), count_by_stack[top[t]]);
        for (USHORT f = 0; f < stack.depth; ++f) {
            const auto address = reinterpret_cast<DWORD64>(stack.frames[f]);
            std::memset(buffer, 0, sizeof buffer);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 511;
            DWORD64 displacement = 0;
            const char* name = SymFromAddr(process, address, &displacement, symbol) ? symbol->Name : "?";
            IMAGEHLP_LINE64 line{};
            line.SizeOfStruct = sizeof line;
            DWORD column = 0;
            if (SymGetLineFromAddr64(process, address, &column, &line)) {
                const char* file_name = line.FileName;
                for (const char* c = line.FileName; *c; ++c)
                    if (*c == '\\' || *c == '/') file_name = c + 1;
                std::fprintf(file, "    %s (%s:%lu)\n", name, file_name, line.LineNumber);
            } else {
                std::fprintf(file, "    %s\n", name);
            }
        }
        std::fprintf(file, "\n");
    }
    std::fclose(file);
}

DWORD WINAPI reporter(void*) {
    const HANDLE process = GetCurrentProcess();
    wchar_t folder[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, folder, MAX_PATH);
    for (DWORD i = length; i > 0; --i)
        if (folder[i - 1] == L'\\' || folder[i - 1] == L'/') {
            folder[i - 1] = 0;
            break;
        }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitializeW(process, folder, TRUE);
    const ULONGLONG start = GetTickCount64();
    std::uint64_t best = 0;
    ULONGLONG series_at = 0;
    for (;;) {
        Sleep(500);
        const double seconds = static_cast<double>(GetTickCount64() - start) / 1000.0;
        AcquireSRWLockShared(&lock);
        const std::uint64_t now = kept_bytes;
        const std::size_t count = kept_count;
        const bool peak = now >= best + (std::uint64_t{128} << 20);
        if (peak) {
            std::memset(by_stack, 0, sizeof by_stack);
            std::memset(count_by_stack, 0, sizeof count_by_stack);
            for (std::size_t i = 0; i < slot_count; ++i) {
                if (!slots[i].pointer) continue;
                by_stack[slots[i].stack] += slots[i].bytes;
                ++count_by_stack[slots[i].stack];
            }
        }
        ReleaseSRWLockShared(&lock);
        if (GetTickCount64() - series_at >= 1000) {
            series_at = GetTickCount64();
            FILE* file = nullptr;
            if (_wfopen_s(&file, series_path, L"a") == 0 && file) {
                std::fprintf(file, "%.1f,%llu,%zu,%llu\n", seconds, static_cast<unsigned long long>(now >> 20), count,
                             static_cast<unsigned long long>(private_bytes() >> 20));
                std::fclose(file);
            }
        }
        if (peak) {
            best = now;
            write_report(process, seconds);
        }
    }
}

BOOL CALLBACK start(PINIT_ONCE, PVOID, PVOID*) {
    const DWORD length = GetEnvironmentVariableW(L"OPENRTS_ALLOC_TRACE", report_path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return TRUE;
    slots = static_cast<Slot*>(VirtualAlloc(nullptr, sizeof(Slot) * slot_count, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    stacks = static_cast<Stack*>(VirtualAlloc(nullptr, sizeof(Stack) * stack_count, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!slots || !stacks) return TRUE;
    std::memcpy(series_path, report_path, sizeof report_path);
    lstrcatW(series_path, L".series");
    FILE* file = nullptr;
    if (_wfopen_s(&file, series_path, L"w") == 0 && file) {
        std::fprintf(file, "seconds,kept_mb,kept_count,private_mb\n");
        std::fclose(file);
    }
    tracing.store(true, std::memory_order_release);
    if (const HANDLE thread = CreateThread(nullptr, 0, reporter, nullptr, 0, nullptr)) CloseHandle(thread);
    return TRUE;
}

bool on() noexcept {
    InitOnceExecuteOnce(&once, start, nullptr, nullptr);
    return tracing.load(std::memory_order_acquire);
}

void* allocate(std::size_t bytes, const bool nothrow) {
    if (bytes == 0) bytes = 1;
    for (;;) {
        if (void* pointer = std::malloc(bytes)) {
            if (bytes >= min_bytes && on()) keep(pointer, bytes);
            return pointer;
        }
        const std::new_handler handler = std::get_new_handler();
        if (!handler) {
            if (nothrow) return nullptr;
            throw std::bad_alloc();
        }
        handler();
    }
}

void release(void* pointer) noexcept {
    if (!pointer) return;
    if (tracing.load(std::memory_order_relaxed) && _msize(pointer) >= min_bytes) drop(pointer);
    std::free(pointer);
}

} // namespace

void* operator new(std::size_t bytes) { return allocate(bytes, false); }
void* operator new[](std::size_t bytes) { return allocate(bytes, false); }
void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept {
    try {
        return allocate(bytes, true);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
    try {
        return allocate(bytes, true);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* pointer) noexcept { release(pointer); }
void operator delete[](void* pointer) noexcept { release(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { release(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { release(pointer); }
void operator delete(void* pointer, const std::nothrow_t&) noexcept { release(pointer); }
void operator delete[](void* pointer, const std::nothrow_t&) noexcept { release(pointer); }

#endif // _WIN32

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/core/crash_report.hpp>

#include <atomic>

#if defined(_WIN32) && defined(_M_X64)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <system_error>
#include <typeinfo>
#include <vector>

#include <openrts/core/core.hpp>

namespace openrts::core {
namespace {

// ntdll's record of the modules unloaded lately (RtlGetUnloadEventTrace).
struct UnloadEvent {
    void* base;
    SIZE_T size;
    ULONG sequence;
    ULONG time_stamp;
    ULONG check_sum;
    WCHAR name[32];
    ULONG version[2];
};

// MSVC's C++ exception (0xE06D7363) on x64: its ThrowInfo and the types it
// may be caught as, by image-relative offsets (ehdata.h's layout).
struct ThrowInfoX64 {
    DWORD attributes;
    int unwind;
    int forward_compat;
    int catchable_types;
};
struct CatchableTypeX64 {
    DWORD properties;
    int type;
    int member_displacement, vbtable_displacement, vbase_displacement;
    int size;
    int copy;
};
struct TypeDescriptorX64 {
    const void* vftable;
    void* spare;
    char name[1];
};

constexpr DWORD cpp_exception = 0xE06D7363;
constexpr DWORD heap_corruption = 0xC0000374;
// A crash without an exception (std::terminate, abort, ...): its record
// carries this code, the report says the reason instead.
constexpr DWORD no_exception = 0xE0000001;

struct Crash {
    EXCEPTION_POINTERS* pointers = nullptr;
    DWORD thread = 0;
    const char* reason = nullptr;
    char exception_text[768]{}; // a C++ exception's type and what(), when known on the crashed thread
};

struct State {
    CrashReportOptions options;
    std::wstring log_file;
    std::wstring dump_folder;
    HANDLE request = nullptr; // auto-reset: a crash to report
    HANDLE done = nullptr;    // manual-reset: reported
    HANDLE reporter = nullptr;
    DWORD reporter_id = 0;
    Crash crash;
    HANDLE log = INVALID_HANDLE_VALUE; // the log file while a report is written
    ULONGLONG started = 0;
    std::string version; // made at install: the report allocates as little as it can
};

State* state = nullptr; // made once, never freed (it is used while the process dies)
std::atomic<CrashNotes> notes{nullptr};
std::atomic<LONG> claimed{0};

// To the log file first (no locks), then to stderr without its lock (the
// crashed thread may hold it).
void write_out(const char* text, const std::size_t size) {
    if (state->log != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(state->log, text, static_cast<DWORD>(size), &written, nullptr);
    }
    _fwrite_nolock(text, 1, size, stderr);
    _fflush_nolock(stderr);
}

void emit(const char* format, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, format);
    const int length = std::vsnprintf(buffer, sizeof buffer - 1, format, args);
    va_end(args);
    if (length < 0) return;
    std::size_t size = std::min<std::size_t>(static_cast<std::size_t>(length), sizeof buffer - 2);
    buffer[size++] = '\n';
    write_out(buffer, size);
}

void note_line(const char* text) { emit("  %s", text); }

const char* file_name_of(const char* path) {
    const char* name = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/') name = p + 1;
    return name;
}

const char* exception_name(const DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer division by zero";
    case EXCEPTION_INT_OVERFLOW: return "integer overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error (the file or disk behind the memory)";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned data";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "floating-point division by zero";
    case EXCEPTION_FLT_INVALID_OPERATION: return "invalid floating-point operation";
    case EXCEPTION_FLT_OVERFLOW: return "floating-point overflow";
    case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "non-continuable exception";
    case cpp_exception: return "C++ exception nobody caught";
    case heap_corruption: return "heap corruption";
    case 0xC0000409: return "stack buffer overrun or fail fast";
    default: return nullptr;
    }
}

// "openrts-server.exe+0x1a2b3" for a code address, or "?" outside modules.
void module_text(const DWORD64 address, char* out, const std::size_t size) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(address), &module)) {
        std::snprintf(out, size, "?");
        return;
    }
    char path[MAX_PATH] = "?";
    GetModuleFileNameA(module, path, MAX_PATH);
    std::snprintf(out, size, "%s+0x%llx", file_name_of(path), static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
}

// The module a code address was in when it is gone now.
void report_unloaded(const DWORD64 address) {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    using Get = UnloadEvent*(NTAPI*)();
    const auto get = ntdll ? reinterpret_cast<Get>(GetProcAddress(ntdll, "RtlGetUnloadEventTrace")) : nullptr;
    const UnloadEvent* events = get ? get() : nullptr;
    if (!events) return;
    for (int i = 0; i < 64; ++i) {
        const auto& e = events[i];
        if (!e.base) continue;
        const auto base = reinterpret_cast<DWORD64>(e.base);
        if (address >= base && address < base + e.size)
            emit("  in %ls, unloaded before the crash (+0x%llx)", e.name, static_cast<unsigned long long>(address - base));
    }
}

// Return addresses on the stack into loaded modules (when the frames do not
// unwind: code of a module that is gone).
void scan_stack(const HANDLE process, const DWORD64 rsp) {
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512]{};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    int shown = 0;
    for (int k = 0; k < 2048 && shown < 24; ++k) {
        DWORD64 value = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<const void*>(rsp + 8ull * k), &value, sizeof value, &got)) break;
        const auto base = SymGetModuleBase64(process, value);
        if (!base) continue;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 displacement = 0;
        if (!SymFromAddr(process, value, &displacement, symbol)) continue;
        char module[MAX_PATH] = "?";
        GetModuleFileNameA(reinterpret_cast<HMODULE>(base), module, MAX_PATH);
        emit("  stack +0x%x: %s +0x%llx [%s]", k * 8, symbol->Name, static_cast<unsigned long long>(displacement), file_name_of(module));
        ++shown;
    }
}

// The thrown C++ type's names (".?AVbad_alloc@std@@") and, for a
// std::exception, its what() (a worker's exception rethrown by a future's
// get() says nothing else: testers 2026-12-05, a crash in a network game).
void report_cpp_exception(const EXCEPTION_RECORD* record) {
    if (record->ExceptionCode != cpp_exception || record->NumberParameters < 4) return;
    const auto object = record->ExceptionInformation[1];
    const auto image = record->ExceptionInformation[3];
    const auto* throw_info = reinterpret_cast<const ThrowInfoX64*>(record->ExceptionInformation[2]);
    if (!object || !image || !throw_info || !throw_info->catchable_types) return;
    const auto* types = reinterpret_cast<const int*>(image + static_cast<ULONG_PTR>(throw_info->catchable_types));
    const int count = types[0];
    char line[1024] = "  C++ exception:";
    std::size_t used = std::strlen(line);
    const std::exception* as_exception = nullptr;
    for (int i = 0; i < count && i < 8; ++i) {
        const auto* type = reinterpret_cast<const CatchableTypeX64*>(image + static_cast<ULONG_PTR>(types[1 + i]));
        const auto* descriptor = reinterpret_cast<const TypeDescriptorX64*>(image + static_cast<ULONG_PTR>(type->type));
        const int added = std::snprintf(line + used, sizeof line - used, " %s", descriptor->name);
        if (added > 0) used = std::min(sizeof line - 1, used + static_cast<std::size_t>(added));
        if (!as_exception && std::strcmp(descriptor->name, ".?AVexception@std@@") == 0 && type->vbtable_displacement < 0)
            as_exception = reinterpret_cast<const std::exception*>(object + static_cast<ULONG_PTR>(type->member_displacement));
    }
    emit("%s", line);
    if (as_exception) emit("  what(): %s", as_exception->what());
}

void report_thread_name(const HANDLE thread, const DWORD id) {
    using Get = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    const auto get = reinterpret_cast<Get>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription"));
    PWSTR name = nullptr;
    if (thread && get && SUCCEEDED(get(thread, &name)) && name && name[0]) {
        emit("  thread %lu (%ls)", static_cast<unsigned long>(id), name);
    } else {
        emit("  thread %lu%s", static_cast<unsigned long>(id), id == GetCurrentThreadId() ? "" : (thread ? "" : " (cannot be opened)"));
    }
    if (name) LocalFree(name);
}

void report_memory() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof counters;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof counters)) {
        emit("  memory: %.0f MB private, working set %.0f MB (at most %.0f MB)", counters.PrivateUsage / 1048576.0,
             counters.WorkingSetSize / 1048576.0, counters.PeakWorkingSetSize / 1048576.0);
    }
    MEMORYSTATUSEX system{};
    system.dwLength = sizeof system;
    if (GlobalMemoryStatusEx(&system)) {
        emit("  computer: %lu%% of %.0f MB memory in use, %.0f MB free; page file %.0f MB free", system.dwMemoryLoad,
             system.ullTotalPhys / 1048576.0, system.ullAvailPhys / 1048576.0, system.ullAvailPageFile / 1048576.0);
    }
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    int threads = 0;
    if (const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof entry;
        const DWORD self = GetCurrentProcessId();
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry))
            if (entry.th32OwnerProcessID == self) ++threads;
        CloseHandle(snapshot);
    }
    const ULONGLONG seconds = (GetTickCount64() - state->started) / 1000;
    emit("  %lu handles, %d threads; running %llu h %02llu min %02llu s", static_cast<unsigned long>(handles), threads, seconds / 3600,
         seconds / 60 % 60, seconds % 60);
}

void report_stack(const HANDLE process, const HANDLE thread, CONTEXT context) {
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = context.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = context.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;
    alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512]{};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
    for (int depth = 0; depth < 64; ++depth) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64,
                         nullptr) ||
            frame.AddrPC.Offset == 0) {
            break;
        }
        const DWORD64 address = frame.AddrPC.Offset;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 511;
        DWORD64 displacement = 0;
        const char* name = SymFromAddr(process, address, &displacement, symbol) ? symbol->Name : "?";
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD column = 0;
        char module[MAX_PATH] = "?";
        const auto base = SymGetModuleBase64(process, address);
        if (base) GetModuleFileNameA(reinterpret_cast<HMODULE>(base), module, MAX_PATH);
        const char* file_name = file_name_of(module);
        if (SymGetLineFromAddr64(process, address, &column, &line)) {
            emit("  #%02d %s (%s:%lu) [%s]", depth, name, line.FileName, static_cast<unsigned long>(line.LineNumber), file_name);
        } else if (name[0] == '?' && name[1] == '\0' && base) {
            // No symbols (no .pdb beside it): the offset in the module, to
            // look up with the release's .pdb.
            emit("  #%02d %s+0x%llx", depth, file_name, static_cast<unsigned long long>(address - base));
        } else {
            emit("  #%02d %s +0x%llx [%s]", depth, name, static_cast<unsigned long long>(displacement), file_name);
        }
    }
}

void write_dump() {
    if (state->dump_folder.empty()) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t path[MAX_PATH * 2];
    std::swprintf(path, sizeof path / sizeof path[0], L"%ls\\crash_%04u-%02u-%02u_%02u-%02u-%02u.dmp", state->dump_folder.c_str(), now.wYear,
                  now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        emit("  minidump: cannot write %ls (error %lu)", path, GetLastError());
        return;
    }
    MINIDUMP_EXCEPTION_INFORMATION exception{};
    exception.ThreadId = state->crash.thread;
    exception.ExceptionPointers = state->crash.pointers;
    exception.ClientPointers = FALSE;
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules |
                                                 MiniDumpWithHandleData | MiniDumpWithProcessThreadData);
    const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, state->crash.pointers ? &exception : nullptr,
                                      nullptr, nullptr);
    const DWORD error = GetLastError();
    CloseHandle(file);
    if (ok) {
        emit("  minidump: %ls", path);
    } else {
        emit("  minidump failed (error 0x%08lX)", error);
        DeleteFileW(path);
    }
}

void write_report() {
    auto& crash = state->crash;
    if (!state->log_file.empty()) {
        state->log = CreateFileW(state->log_file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    const char* program = state->options.program.c_str();
    const auto* record = crash.pointers ? crash.pointers->ExceptionRecord : nullptr;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    emit("");
    if (crash.reason) {
        emit("%s crashed: %s", program, crash.reason);
    } else if (record) {
        const char* name = exception_name(record->ExceptionCode);
        emit("%s crashed: exception 0x%08lX at %p%s%s%s", program, static_cast<unsigned long>(record->ExceptionCode), record->ExceptionAddress,
             name ? " (" : "", name ? name : "", name ? ")" : "");
    }
    emit("  %04u-%02u-%02u %02u:%02u:%02u.%03u, version %s", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
         now.wMilliseconds, state->version.c_str());
    if (record && !crash.reason) {
        char where[MAX_PATH + 32];
        module_text(reinterpret_cast<DWORD64>(record->ExceptionAddress), where, sizeof where);
        emit("  in %s", where);
        if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
            record->NumberParameters >= 2) {
            const auto kind = record->ExceptionInformation[0];
            emit("  %s address %p", kind == 0 ? "reading" : kind == 8 ? "executing" : "writing",
                 reinterpret_cast<void*>(record->ExceptionInformation[1]));
        }
        report_cpp_exception(record);
    }
    if (crash.exception_text[0]) emit("  %s", crash.exception_text);
    const HANDLE process = GetCurrentProcess();
    const bool other = crash.thread != GetCurrentThreadId();
    const HANDLE thread = other ? OpenThread(THREAD_ALL_ACCESS, FALSE, crash.thread) : GetCurrentThread();
    report_thread_name(thread, crash.thread);
    report_memory();
    if (crash.pointers) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
        // The .pdb beside the program.
        wchar_t folder[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, folder, MAX_PATH);
        if (wchar_t* slash = std::wcsrchr(folder, L'\\')) *slash = 0;
        SymInitializeW(process, folder, TRUE);
        const auto* context = crash.pointers->ContextRecord;
        if (!SymGetModuleBase64(process, context->Rip)) {
            report_unloaded(context->Rip);
            scan_stack(process, context->Rsp);
        }
        emit("  the stack:");
        report_stack(process, thread, *context);
    }
    if (const auto more = notes.load()) {
        emit("  the program's notes:");
        more(note_line);
    }
    write_dump();
    emit("end of the crash report");
    if (other && thread) CloseHandle(thread);
    if (state->log != INVALID_HANDLE_VALUE) {
        CloseHandle(state->log);
        state->log = INVALID_HANDLE_VALUE;
    }
}

DWORD WINAPI reporter_main(void*) {
    for (;;) {
        WaitForSingleObject(state->request, INFINITE);
        write_report();
        SetEvent(state->done);
    }
}

// The report of this thread's crash, written on the reporter's thread (a
// stack overflow leaves this one no stack to spare). A second thread crashing
// meanwhile waits for the first one's report.
void report(EXCEPTION_POINTERS* pointers, const char* reason, const char* exception_text) {
    if (!state) return;
    if (claimed.exchange(1) != 0) {
        if (GetCurrentThreadId() != state->reporter_id) WaitForSingleObject(state->done, 120000);
        return;
    }
    state->crash.pointers = pointers;
    state->crash.thread = GetCurrentThreadId();
    state->crash.reason = reason;
    if (exception_text) std::snprintf(state->crash.exception_text, sizeof state->crash.exception_text, "%s", exception_text);
    if (state->reporter && GetCurrentThreadId() != state->reporter_id) {
        SetEvent(state->request);
        WaitForSingleObject(state->done, 120000);
    } else {
        write_report();
        SetEvent(state->done);
    }
}

[[noreturn]] void end_now(const UINT code) {
    TerminateProcess(GetCurrentProcess(), code);
    ExitProcess(code);
}

// A crash without an exception: this thread's context as it is now.
void report_here(const char* reason, const char* exception_text) {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = no_exception;
    record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
    EXCEPTION_POINTERS pointers{&record, &context};
    report(&pointers, reason, exception_text);
}

[[noreturn]] void finish() {
    if (state && state->options.end_process) end_now(3);
    // As without the report: the CRT's abort.
    std::signal(SIGABRT, SIG_DFL);
    std::abort();
}

// The exception being handled on this thread (std::terminate called while
// one propagates), as "type: what()".
void current_exception_text(char* out, const std::size_t size) {
    out[0] = 0;
    try {
        if (const auto current = std::current_exception()) std::rethrow_exception(current);
    } catch (const std::system_error& e) {
        std::snprintf(out, size, "C++ exception %s (code %d): %s", typeid(e).name(), e.code().value(), e.what());
    } catch (const std::exception& e) {
        std::snprintf(out, size, "C++ exception %s: %s", typeid(e).name(), e.what());
    } catch (...) {
        std::snprintf(out, size, "a C++ exception that is not a std::exception");
    }
}

void on_terminate() {
    char text[768];
    current_exception_text(text, sizeof text);
    report_here("std::terminate (an exception nobody caught, or one out of a noexcept function)", text);
    finish();
}

void on_abort(int) {
    char text[768];
    current_exception_text(text, sizeof text);
    report_here("abort() (in a thread: often an exception nobody caught)", text);
    finish();
}

void on_purecall() {
    report_here("a pure virtual function was called (an object used while it was being destroyed)", nullptr);
    finish();
}

void on_invalid_parameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    report_here("an invalid parameter to a C runtime function", nullptr);
    finish();
}

LONG WINAPI on_unhandled(EXCEPTION_POINTERS* info) {
    report(info, nullptr, nullptr);
    if (state->options.end_process) end_now(info->ExceptionRecord->ExceptionCode);
    return EXCEPTION_CONTINUE_SEARCH;
}

// A corrupted heap ends the process without the unhandled-exception filter;
// it is seen here first.
LONG WINAPI on_vectored(EXCEPTION_POINTERS* info) {
    if (info->ExceptionRecord->ExceptionCode != heap_corruption) return EXCEPTION_CONTINUE_SEARCH;
    report(info, nullptr, nullptr);
    if (state->options.end_process) end_now(heap_corruption);
    return EXCEPTION_CONTINUE_SEARCH;
}

// The newest `keep` crash_*.dmp in the folder stay (their names sort by time).
void prune_dumps(const std::filesystem::path& folder, const std::size_t keep) {
    std::error_code error;
    std::vector<std::filesystem::path> dumps;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        const auto name = entry.path().filename().wstring();
        if (name.rfind(L"crash_", 0) == 0 && entry.path().extension() == L".dmp") dumps.push_back(entry.path());
    }
    std::sort(dumps.begin(), dumps.end());
    for (std::size_t i = 0; i + keep < dumps.size(); ++i) std::filesystem::remove(dumps[i], error);
}

} // namespace

void install_crash_report(CrashReportOptions options) {
    if (!state) {
        state = new State();
        state->request = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        state->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        state->started = GetTickCount64();
        state->version = version_text();
        // Its own stack: 256 KB is plenty for dbghelp.
        state->reporter = CreateThread(nullptr, 256 * 1024, reporter_main, nullptr, 0, &state->reporter_id);
        if (state->reporter) {
            using Set = HRESULT(WINAPI*)(HANDLE, PCWSTR);
            if (const auto set = reinterpret_cast<Set>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")))
                set(state->reporter, L"crash report");
        }
    }
    state->options = std::move(options);
    state->log_file = state->options.log_file.wstring();
    state->dump_folder = state->options.dump_folder.wstring();
    if (!state->dump_folder.empty()) {
        std::error_code error;
        std::filesystem::create_directories(state->options.dump_folder, error);
        prune_dumps(state->options.dump_folder, 9);
    }
    SetUnhandledExceptionFilter(on_unhandled);
    static bool once = false;
    if (!once) {
        once = true;
        AddVectoredExceptionHandler(0, on_vectored);
    }
    std::set_terminate(on_terminate);
    std::signal(SIGABRT, on_abort);
    _set_purecall_handler(on_purecall);
    _set_invalid_parameter_handler(on_invalid_parameter);
    // No CRT message box or Windows error report of its own for abort():
    // the report above is the one.
    if (state->options.end_process) _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

void set_crash_notes(const CrashNotes more) { notes = more; }

void name_this_thread(const char* name) {
    using Set = HRESULT(WINAPI*)(HANDLE, PCWSTR);
    static const auto set = reinterpret_cast<Set>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"));
    if (!set || !name) return;
    wchar_t wide[128];
    const int length = MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 128);
    if (length <= 0) return;
    wide[127] = 0;
    set(GetCurrentThread(), wide);
}

} // namespace openrts::core

#else

namespace openrts::core {
void install_crash_report(CrashReportOptions) {}
void set_crash_notes(CrashNotes) {}
void name_this_thread(const char*) {}
} // namespace openrts::core

#endif

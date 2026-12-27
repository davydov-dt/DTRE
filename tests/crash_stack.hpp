#pragma once

// A test that falls says where: the exception, the registers, the code there
// and the stack. For what falls on the build server only.

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#undef far
#undef near
#endif

namespace openrts::tests {

// What the test adds to the first line ("after check 12: ...").
inline std::function<std::string()> crash_note;

#if defined(_WIN32)
inline LONG WINAPI report_crash(EXCEPTION_POINTERS* e) {
    const auto base = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto at = reinterpret_cast<std::uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    std::fprintf(stderr, "CRASH 0x%08lX at +0x%llX%s\n", static_cast<unsigned long>(e->ExceptionRecord->ExceptionCode),
                 static_cast<unsigned long long>(at - base), crash_note ? crash_note().c_str() : "");
    // What it touched, the registers and the code there, for a disassembler.
    const auto* record = e->ExceptionRecord;
    if (record->NumberParameters >= 2)
        std::fprintf(stderr, "  access %llu at 0x%llX\n", static_cast<unsigned long long>(record->ExceptionInformation[0]),
                     static_cast<unsigned long long>(record->ExceptionInformation[1]));
    const CONTEXT& r = *e->ContextRecord;
    std::fprintf(stderr, "  rax %llX rbx %llX rcx %llX rdx %llX rsi %llX rdi %llX rbp %llX rsp %llX\n", r.Rax, r.Rbx, r.Rcx, r.Rdx, r.Rsi,
                 r.Rdi, r.Rbp, r.Rsp);
    std::fprintf(stderr, "  r8 %llX r9 %llX r10 %llX r11 %llX r12 %llX r13 %llX r14 %llX r15 %llX\n", r.R8, r.R9, r.R10, r.R11, r.R12,
                 r.R13, r.R14, r.R15);
    std::fprintf(stderr, "  code at rip-64:");
    for (int i = -64; i < 32; ++i) std::fprintf(stderr, "%s%02X", i == 0 ? " | " : " ", static_cast<const unsigned char*>(record->ExceptionAddress)[i]);
    std::fprintf(stderr, "\n");
    // Its stack, by the PDB beside the program (openrts_test_with_pdb); of a library without one, its exported names.
    const HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    if (SymInitialize(process, nullptr, TRUE)) {
        CONTEXT context = *e->ContextRecord;
        STACKFRAME64 frame{};
        frame.AddrPC.Offset = context.Rip;
        frame.AddrFrame.Offset = context.Rbp;
        frame.AddrStack.Offset = context.Rsp;
        frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
        for (int i = 0; i < 32 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame, &context, nullptr,
                                              SymFunctionTableAccess64, SymGetModuleBase64, nullptr); ++i) {
            alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 511;
            DWORD64 into = 0;
            DWORD column = 0;
            IMAGEHLP_LINE64 line{};
            line.SizeOfStruct = sizeof(line);
            const bool named = SymFromAddr(process, frame.AddrPC.Offset, &into, symbol);
            const bool lined = SymGetLineFromAddr64(process, frame.AddrPC.Offset, &column, &line);
            IMAGEHLP_MODULE64 module{};
            module.SizeOfStruct = sizeof(module);
            const bool known = SymGetModuleInfo64(process, frame.AddrPC.Offset, &module);
            std::fprintf(stderr, "  #%d %s!%s+0x%llX %s:%lu\n", i, known ? module.ModuleName : "?", named ? symbol->Name : "?", static_cast<unsigned long long>(into),
                         lined ? line.FileName : "?", lined ? static_cast<unsigned long>(line.LineNumber) : 0ul);
        }
    }
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

inline void say_where_it_falls() {
#if defined(_WIN32)
    ULONG guarantee = 64 * 1024; // room for the report after a stack overflow
    SetThreadStackGuarantee(&guarantee);
    SetUnhandledExceptionFilter(report_crash);
#endif
}

} // namespace openrts::tests

// What the tests use that Windows spells differently. On Windows it is included in every test (CMake, /FI).
#pragma once
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <crtdbg.h>
#include <cstdio>
#include <cstdlib>
#include <windows.h>
#undef near  // windows.h's macros, for names the code uses
#undef far
#define setenv(name, value, overwrite) _putenv_s(name, value)

namespace {
// A failed check or a crash says so on stderr and ends the test; the runner has nobody to click a dialog.
inline const bool windows_quiet = [] {
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    for (int kind = 0; kind < _CRT_ERRCNT; ++kind) _CrtSetReportMode(kind, _CRTDBG_MODE_FILE), _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
        std::fprintf(stderr, "crash: code %08lx at %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
        void* frames[24];
        const unsigned n = CaptureStackBackTrace(0, 24, frames, nullptr);
        for (unsigned i = 0; i < n; ++i) {
            HMODULE mod = nullptr;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(frames[i]), &mod);
            char name[260] = "?";
            if (mod) GetModuleFileNameA(mod, name, sizeof name);
            std::fprintf(stderr, "  %s+%llx\n", name, static_cast<unsigned long long>(static_cast<const char*>(frames[i]) - reinterpret_cast<const char*>(mod)));
        }
        std::fflush(stderr);
        return EXCEPTION_EXECUTE_HANDLER;
    });
    return true;
}();
}  // namespace
#endif

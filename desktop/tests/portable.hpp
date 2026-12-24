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

// The project's Python (its .venv), run with PYTHONPATH and the working folder at the project root.
// `what` is a script's path (ends in .py) or code for -c; args follow it; stdout goes to out_file when given.
// Returns the exit code, -1 when it could not start.
#include <filesystem>
#include <string>
#include <vector>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
inline int python_in(const std::string& root, const std::string& what, const std::vector<std::string>& args, const std::string& out_file = "") {
    namespace fs = std::filesystem;
    const bool script = what.size() > 3 && what.compare(what.size() - 3, 3, ".py") == 0;
#ifdef _WIN32
    const std::string python = (fs::path(root) / ".venv" / "Scripts" / "python.exe").string();
    auto quoted = [](const std::string& s) {
        std::string q = "\"";
        for (char c : s) q += c == '"' ? std::string("\\\"") : std::string(1, c);
        return q + "\"";
    };
    std::string line = quoted(python);
    if (!script) line += " -c";
    line += " " + quoted(what);
    for (const auto& a : args) line += " " + quoted(a);
    _putenv_s("PYTHONPATH", root.c_str());
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out = INVALID_HANDLE_VALUE;
    STARTUPINFOA si{};
    si.cb = sizeof si;
    if (!out_file.empty()) {
        out = CreateFileA(out_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) return -1;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = out;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    }
    PROCESS_INFORMATION pi{};
    std::vector<char> buf(line.begin(), line.end());
    buf.push_back('\0');
    const BOOL ok = CreateProcessA(nullptr, buf.data(), nullptr, nullptr, TRUE, 0, nullptr, root.c_str(), &si, &pi);
    if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
    if (!ok) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
#else
    const std::string python = (fs::path(root) / ".venv" / "bin" / "python").string();
    std::vector<std::string> argv_s{python};
    if (!script) argv_s.push_back("-c");
    argv_s.push_back(what);
    argv_s.insert(argv_s.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : argv_s) argv.push_back(s.data());
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (!out_file.empty()) {
            const int fd = open(out_file.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0 || dup2(fd, 1) < 0) _exit(127);
            close(fd);
        }
        setenv("PYTHONPATH", root.c_str(), 1);
        if (chdir(root.c_str()) != 0) _exit(127);
        execv(python.c_str(), argv.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}
}  // namespace

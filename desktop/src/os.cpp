#include "os.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <csignal>
#include <cstdlib>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace f0craft::desk::os {

namespace fs = std::filesystem;

#ifdef _WIN32

namespace {
fs::path var(const wchar_t* name) { const wchar_t* v = _wgetenv(name); return v && *v ? fs::path(v) : fs::path(); }
fs::path or_here(fs::path p) { return p.empty() ? fs::path(".") : p; }
HANDLE job() {  // closed by Windows when this process ends, which ends what is in it
    static const HANDLE j = [] {
        HANDLE h = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION i{};
        i.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (h) SetInformationJobObject(h, JobObjectExtendedLimitInformation, &i, sizeof i);
        return h;
    }();
    return j;
}
}  // namespace

fs::path data() { auto d = var(L"F0CRAFT_DATA"); return d.empty() ? or_here(var(L"LOCALAPPDATA")) / "F0Craft" : d; }
fs::path config() { auto d = var(L"F0CRAFT_CONFIG"); return d.empty() ? or_here(var(L"APPDATA")) / "F0Craft" : d; }
fs::path python(const fs::path& venv) { return venv / "Scripts" / "python.exe"; }

std::intptr_t start(const fs::path& program, const std::vector<std::string>& args, const fs::path& dir) {
    if (var(L"F0CRAFT_DATA").empty()) SetEnvironmentVariableW(L"F0CRAFT_DATA", data().c_str());  // the server's default is a Linux folder
    std::wstring line = L"\"" + program.wstring() + L"\"";
    for (const auto& a : args) line += L" \"" + fs::path(a).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, dir.c_str(), &si, &pi)) return 0;
    if (job()) AssignProcessToJobObject(job(), pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return reinterpret_cast<std::intptr_t>(pi.hProcess);
}
void stop(std::intptr_t child) {
    if (child <= 0) return;
    const auto h = reinterpret_cast<HANDLE>(child);
    TerminateProcess(h, 1);
    WaitForSingleObject(h, 2000);
    CloseHandle(h);
}

std::tm utc(std::time_t t) { std::tm u{}; gmtime_s(&u, &t); return u; }

#else

namespace {
fs::path var(const char* name) { const char* v = std::getenv(name); return v && *v ? fs::path(v) : fs::path(); }
fs::path home() { auto h = var("HOME"); return h.empty() ? fs::path(".") : h; }
}  // namespace

fs::path data() { auto d = var("F0CRAFT_DATA"); return d.empty() ? home() / ".local/share/f0craft" : d; }
fs::path config() { auto d = var("F0CRAFT_CONFIG"); return d.empty() ? home() / ".config/f0craft" : d; }
fs::path python(const fs::path& venv) { return venv / "bin/python"; }

std::intptr_t start(const fs::path& program, const std::vector<std::string>& args, const fs::path& dir) {
    // Made before the fork: the child may not allocate.
    const std::string path = program.string(), folder = dir.string(), name = program.filename().string();
    std::vector<char*> argv{const_cast<char*>(name.c_str())};
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const int parent = ::getpid();
    const int child = ::fork();
    if (child) return child;
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);  // it ends with us, also when we crash
    if (::getppid() != parent || ::chdir(folder.c_str())) ::_exit(1);
    ::execv(path.c_str(), argv.data());
    ::_exit(1);
}
void stop(std::intptr_t child) {
    if (child <= 0) return;
    const auto pid = static_cast<pid_t>(child);
    ::kill(pid, SIGTERM);
    for (int i = 0; i < 20 && ::waitpid(pid, nullptr, WNOHANG) == 0; ++i) ::usleep(100'000);  // an analysis may hold it up: it goes when it can
}

std::tm utc(std::time_t t) { std::tm u{}; gmtime_r(&t, &u); return u; }

#endif

}  // namespace f0craft::desk::os

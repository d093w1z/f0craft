// A VST3 for plugins_test that crashes as soon as it is loaded.
#ifdef _WIN32
#include <cstdlib>
static const int crash = (std::abort(), 0);  // runs when the library loads

extern "C" __declspec(dllexport) void* GetPluginFactory() { return nullptr; }
#else
#include <sys/resource.h>

__attribute__((constructor)) static void crash() {
    const rlimit none{0, 0};
    setrlimit(RLIMIT_CORE, &none);  // no core file for it
    __builtin_trap();
}

extern "C" __attribute__((visibility("default"))) void* GetPluginFactory() { return nullptr; }
#endif

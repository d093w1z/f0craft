// A VST3 for plugins_test that crashes as soon as it is loaded.
#include <sys/resource.h>

__attribute__((constructor)) static void crash() {
    const rlimit none{0, 0};
    setrlimit(RLIMIT_CORE, &none);  // no core file for it
    __builtin_trap();
}

extern "C" __attribute__((visibility("default"))) void* GetPluginFactory() { return nullptr; }

// The JACK library, found when the program starts instead of linked: PipeWire's where there is one, else
// JACK's own. A computer with neither still runs the application and is told what is missing.
#include <jack/jack.h>
#include <jack/midiport.h>

#include <dlfcn.h>
#include <initializer_list>

namespace {
void* library() {
    static void* const lib = [] {
        for (const char* name : {"/usr/lib/x86_64-linux-gnu/pipewire-0.3/jack/libjack.so.0", "/usr/lib64/pipewire-0.3/jack/libjack.so.0", "/usr/lib/pipewire-0.3/jack/libjack.so.0", "libjack.so.0"})
            if (void* l = dlopen(name, RTLD_NOW | RTLD_LOCAL)) return l;
        return static_cast<void*>(nullptr);
    }();
    return lib;
}
template <class F> F find(const char* name) { return library() ? reinterpret_cast<F>(dlsym(library(), name)) : nullptr; }
}  // namespace

// Every function is looked up before the client is opened, so the audio callback only calls it.
#define CALL(R, name, params, args, none)                        \
    static R(*const name##_) params = find<R(*) params>(#name);  \
    extern "C" R name params { return name##_ ? name##_ args : none; }

static jack_client_t* (*const open_)(const char*, jack_options_t, jack_status_t*, ...) = find<jack_client_t* (*)(const char*, jack_options_t, jack_status_t*, ...)>("jack_client_open");
extern "C" jack_client_t* jack_client_open(const char* name, jack_options_t o, jack_status_t* s, ...) {
    if (s) *s = jack_status_t(0);
    return open_ ? open_(name, o, s) : nullptr;
}
CALL(int, jack_client_close, (jack_client_t* c), (c), 0)
CALL(int, jack_activate, (jack_client_t* c), (c), 1)
CALL(int, jack_deactivate, (jack_client_t* c), (c), 1)
CALL(void, jack_free, (void* p), (p), void())
CALL(void, jack_on_shutdown, (jack_client_t* c, JackShutdownCallback f, void* a), (c, f, a), void())
CALL(int, jack_set_process_callback, (jack_client_t* c, JackProcessCallback f, void* a), (c, f, a), 1)
CALL(jack_nframes_t, jack_get_sample_rate, (jack_client_t* c), (c), 48000)
CALL(jack_nframes_t, jack_get_buffer_size, (jack_client_t* c), (c), 256)
CALL(jack_nframes_t, jack_last_frame_time, (const jack_client_t* c), (c), 0)
CALL(jack_time_t, jack_frames_to_time, (const jack_client_t* c, jack_nframes_t n), (c, n), 0)
CALL(jack_time_t, jack_get_time, (), (), 0)
CALL(jack_port_t*, jack_port_register, (jack_client_t* c, const char* n, const char* t, unsigned long f, unsigned long b), (c, n, t, f, b), nullptr)
CALL(void*, jack_port_get_buffer, (jack_port_t* p, jack_nframes_t n), (p, n), nullptr)
CALL(const char*, jack_port_name, (const jack_port_t* p), (p), "")
CALL(int, jack_port_connected, (const jack_port_t* p), (p), 0)
CALL(int, jack_port_connected_to, (const jack_port_t* p, const char* n), (p, n), 0)
CALL(const char**, jack_port_get_connections, (const jack_port_t* p), (p), nullptr)
CALL(void, jack_port_get_latency_range, (jack_port_t* p, jack_latency_callback_mode_t m, jack_latency_range_t* r), (p, m, r), void())
CALL(int, jack_port_disconnect, (jack_client_t* c, jack_port_t* p), (c, p), 1)
CALL(int, jack_connect, (jack_client_t* c, const char* a, const char* b), (c, a, b), 1)
CALL(const char**, jack_get_ports, (jack_client_t* c, const char* n, const char* t, unsigned long f), (c, n, t, f), nullptr)
CALL(jack_nframes_t, jack_midi_get_event_count, (void* b), (b), 0)
CALL(int, jack_midi_event_get, (jack_midi_event_t* e, void* b, uint32_t i), (e, b, i), 1)

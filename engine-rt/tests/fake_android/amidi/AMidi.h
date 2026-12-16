// The part of Android's native MIDI that AAudioEngine uses, played by tests/aaudio_engine_test.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <sys/types.h>
struct AMidiDevice {};
struct AMidiOutputPort {};
enum { AMEDIA_OK = 0, AMIDI_OPCODE_DATA = 1 };
inline ssize_t AMidiDevice_getNumOutputPorts(const AMidiDevice*) { return 1; }
inline int AMidiDevice_release(const AMidiDevice*) { return 0; }
inline int AMidiOutputPort_open(const AMidiDevice*, int, AMidiOutputPort** p) { static AMidiOutputPort port; return *p = &port, AMEDIA_OK; }
inline void AMidiOutputPort_close(const AMidiOutputPort*) {}
ssize_t AMidiOutputPort_receive(const AMidiOutputPort*, std::int32_t* op, std::uint8_t* buf, std::size_t max, std::size_t* size, std::int64_t* ns);

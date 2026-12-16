// The part of Android's AAudio that AAudioEngine uses, played by tests/aaudio_engine_test.cpp.
#pragma once
#include <cstdint>
struct AAudioStream;
struct AAudioStreamBuilder;
using aaudio_result_t = std::int32_t;
using aaudio_direction_t = int;
using aaudio_input_preset_t = int;
using aaudio_data_callback_result_t = int;
enum { AAUDIO_OK = 0, AAUDIO_DIRECTION_OUTPUT = 0, AAUDIO_DIRECTION_INPUT, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY = 12, AAUDIO_SHARING_MODE_EXCLUSIVE = 0,
       AAUDIO_FORMAT_PCM_I16 = 1, AAUDIO_FORMAT_PCM_FLOAT = 2, AAUDIO_CALLBACK_RESULT_CONTINUE = 0, AAUDIO_INPUT_PRESET_UNPROCESSED = 9 };
using DataCallback = aaudio_data_callback_result_t (*)(AAudioStream*, void*, void*, std::int32_t);
using ErrorCallback = void (*)(AAudioStream*, void*, aaudio_result_t);
aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder**);
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, aaudio_direction_t);
inline void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int) {}
inline void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, int) {}
inline void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, int) {}
inline void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder*, int) {}
inline void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int) {}
inline void AAudioStreamBuilder_setInputPreset(AAudioStreamBuilder*, int) {}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder*, DataCallback, void*);
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder*, ErrorCallback, void*);
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder*, AAudioStream**);
inline void AAudioStreamBuilder_delete(AAudioStreamBuilder*) {}
inline const char* AAudio_convertResultToText(aaudio_result_t) { return "error"; }
inline aaudio_result_t AAudioStream_requestStart(AAudioStream*) { return AAUDIO_OK; }
inline aaudio_result_t AAudioStream_requestStop(AAudioStream*) { return AAUDIO_OK; }
inline aaudio_result_t AAudioStream_close(AAudioStream*) { return AAUDIO_OK; }
inline int AAudioStream_getFramesPerBurst(AAudioStream*) { return 192; }
inline int AAudioStream_setBufferSizeInFrames(AAudioStream*, int n) { return n; }
inline int AAudioStream_getBufferSizeInFrames(AAudioStream*) { return 384; }
inline int AAudioStream_getSampleRate(AAudioStream*) { return 48000; }
inline int AAudioStream_getSharingMode(AAudioStream*) { return 0; }
inline int AAudioStream_getPerformanceMode(AAudioStream*) { return 12; }
inline int AAudioStream_getXRunCount(AAudioStream*) { return 0; }
inline int AAudioStream_getDeviceId(AAudioStream*) { return 1; }
std::int64_t AAudioStream_getFramesWritten(AAudioStream*);
std::int64_t AAudioStream_getFramesRead(AAudioStream*);
aaudio_result_t AAudioStream_read(AAudioStream*, void*, std::int32_t, std::int64_t);
aaudio_result_t AAudioStream_getTimestamp(AAudioStream*, int, std::int64_t* frame, std::int64_t* ns);

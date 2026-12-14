// Linux host stand-in for the NDK's AAudio: no output device. Creating a stream
// builder fails, so warden_audio.cc keeps its render worker on the steady clock and
// the title's audio callbacks still run every 256 samples; frames are discarded.
#pragma once
#include <cstdint>

typedef int32_t aaudio_result_t;
typedef int32_t aaudio_format_t;
typedef int32_t aaudio_data_callback_result_t;
struct AAudioStream;
struct AAudioStreamBuilder;
typedef aaudio_data_callback_result_t (*AAudioStream_dataCallback)(AAudioStream*, void*, void*,
                                                                   int32_t);
typedef void (*AAudioStream_errorCallback)(AAudioStream*, void*, aaudio_result_t);

enum {
  AAUDIO_OK = 0,
  AAUDIO_ERROR_UNAVAILABLE = -889,
  AAUDIO_CALLBACK_RESULT_CONTINUE = 0,
  AAUDIO_DIRECTION_OUTPUT = 0,
  AAUDIO_FORMAT_PCM_I16 = 1,
  AAUDIO_FORMAT_PCM_FLOAT = 2,
  AAUDIO_SHARING_MODE_EXCLUSIVE = 0,
  AAUDIO_PERFORMANCE_MODE_LOW_LATENCY = 12,
  AAUDIO_USAGE_GAME = 14,
  AAUDIO_CONTENT_TYPE_MUSIC = 2,
};

inline const char* AAudio_convertResultToText(aaudio_result_t) { return "no audio on the host"; }
inline aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** b) {
  *b = nullptr;
  return AAUDIO_ERROR_UNAVAILABLE;
}
inline void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, aaudio_format_t) {}
inline void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setUsage(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setContentType(AAudioStreamBuilder*, int32_t) {}
inline void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder*, AAudioStream_dataCallback,
                                                void*) {}
inline void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder*, AAudioStream_errorCallback,
                                                 void*) {}
inline aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder*, AAudioStream** s) {
  *s = nullptr;
  return AAUDIO_ERROR_UNAVAILABLE;
}
inline aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder*) { return AAUDIO_OK; }
inline aaudio_result_t AAudioStream_close(AAudioStream*) { return AAUDIO_OK; }
inline aaudio_result_t AAudioStream_requestStart(AAudioStream*) { return AAUDIO_ERROR_UNAVAILABLE; }
inline aaudio_result_t AAudioStream_requestStop(AAudioStream*) { return AAUDIO_OK; }
inline aaudio_result_t AAudioStream_requestPause(AAudioStream*) { return AAUDIO_OK; }
inline int32_t AAudioStream_getChannelCount(AAudioStream*) { return 2; }
inline aaudio_format_t AAudioStream_getFormat(AAudioStream*) { return AAUDIO_FORMAT_PCM_FLOAT; }
inline int32_t AAudioStream_getFramesPerBurst(AAudioStream*) { return 256; }
inline aaudio_result_t AAudioStream_setBufferSizeInFrames(AAudioStream*, int32_t n) { return n; }
inline int32_t AAudioStream_getBufferSizeInFrames(AAudioStream*) { return 512; }
inline int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream*) { return 512; }
inline int32_t AAudioStream_getDeviceId(AAudioStream*) { return 0; }
inline int32_t AAudioStream_getSampleRate(AAudioStream*) { return 48000; }
inline int32_t AAudioStream_getPerformanceMode(AAudioStream*) { return 0; }
inline int32_t AAudioStream_getSharingMode(AAudioStream*) { return 0; }

// Stand-in for Android's AAudio.h: only the names aaudio_audio_sink.cpp uses, so that file can be compiled and run on a PC.
#pragma once
#include <cstdint>
#include <time.h>
typedef int32_t aaudio_result_t, aaudio_direction_t, aaudio_sharing_mode_t, aaudio_format_t, aaudio_performance_mode_t, aaudio_session_id_t;
typedef int32_t aaudio_data_callback_result_t;
struct AAudioStream { int number; };
struct AAudioStreamBuilder { int unused; };
typedef aaudio_data_callback_result_t (*AAudioStream_dataCallback)(AAudioStream*, void*, void*, int32_t);
typedef void (*AAudioStream_errorCallback)(AAudioStream*, void*, aaudio_result_t);
enum { AAUDIO_OK = 0, AAUDIO_UNSPECIFIED = 0, AAUDIO_DIRECTION_OUTPUT = 0, AAUDIO_SHARING_MODE_EXCLUSIVE = 0, AAUDIO_SHARING_MODE_SHARED = 1,
       AAUDIO_FORMAT_PCM_I16 = 1, AAUDIO_PERFORMANCE_MODE_NONE = 10, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY = 12, AAUDIO_SESSION_ID_ALLOCATE = 0,
       AAUDIO_CALLBACK_RESULT_CONTINUE = 0, AAUDIO_CALLBACK_RESULT_STOP = 1, AAUDIO_ERROR_DISCONNECTED = -899 };

/* Stand-in for the Android platform header <log/log.h>, written for MIDIBottleneck Player (not part of Sonivox).
   Sonivox uses only ALOGE / ALOGW (error and warning lines in the log) and android_errorWriteLog (a security-bug marker
   of the Android platform build); here the first two write to logcat (or stderr off Android) and the last does nothing. */
#ifndef MIDIBN_SONIVOX_STUB_LOG_H
#define MIDIBN_SONIVOX_STUB_LOG_H

#include <stdbool.h>   /* the platform log header brings in bool/false, which eas_smf.c relies on */

#ifndef LOG_TAG
#define LOG_TAG "Sonivox"
#endif

#ifdef __ANDROID__
#include <android/log.h>
#define ALOGE(...) ((void)__android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__))
#define ALOGW(...) ((void)__android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__))
#else
#include <stdio.h>
#define ALOGE(...) ((void)(fprintf(stderr, LOG_TAG ": " __VA_ARGS__), fputc('\n', stderr)))
#define ALOGW(...) ALOGE(__VA_ARGS__)
#endif

static inline int android_errorWriteLog(int tag, const char* subTag)
{
    (void)tag;
    (void)subTag;
    return 0;
}

#endif

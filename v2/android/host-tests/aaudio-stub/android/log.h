// Stand-in for Android's log.h (see aaudio_reopen_test.cpp).
#pragma once
enum { ANDROID_LOG_INFO = 4 };
inline int __android_log_print(int, const char*, const char*, ...) { return 0; }

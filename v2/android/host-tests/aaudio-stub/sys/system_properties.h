// Stand-in for Android's system_properties.h: the phone of the test runs Android 11 (API 30).
#pragma once
enum { PROP_VALUE_MAX = 92 };
inline int __system_property_get(const char*, char* value) { value[0] = '3'; value[1] = '0'; value[2] = 0; return 2; }

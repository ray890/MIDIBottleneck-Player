// (from ../readfuzz): what the compiler's undefined-behaviour checks call (clang -fsanitize-minimal-runtime with recovery). The Android
// toolchain has no ready-made library for Windows programs, so these few functions stand in for it: each place is reported once.
#include <windows.h>
#include <intrin.h>
#include <mutex>
extern void rf_undefined(const char* kind, void* where);
static void note(const char* kind, void* where)
{
    static void* seen[4096];
    static int count = 0;
    static std::mutex lock;
    {
        std::lock_guard<std::mutex> hold(lock);
        for (int i = 0; i < count; ++i) if (seen[i] == where) return;
        if (count < 4096) seen[count++] = where;
    }
    rf_undefined(kind, where);
}
#define H(name) \
    extern "C" __declspec(noinline) void __ubsan_handle_##name##_minimal() { note(#name, _ReturnAddress()); } \
    extern "C" __declspec(noinline) void __ubsan_handle_##name##_minimal_abort() { note(#name, _ReturnAddress()); __debugbreak(); }
H(type_mismatch) H(alignment_assumption) H(add_overflow) H(sub_overflow) H(mul_overflow) H(negate_overflow) H(divrem_overflow)
H(shift_out_of_bounds) H(out_of_bounds) H(local_out_of_bounds) H(builtin_unreachable) H(missing_return) H(vla_bound_not_positive)
H(float_cast_overflow) H(load_invalid_value) H(invalid_builtin) H(function_type_mismatch) H(implicit_conversion) H(nonnull_arg)
H(nonnull_return) H(nullability_arg) H(nullability_return) H(pointer_overflow)

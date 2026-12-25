// What a header may give both the SSE2 copy and the plain code: the linker keeps one copy for everybody (here the SSE2 one).
// The functions store their result: with a float return value the compiler would use no SSE instruction, and prove nothing.
#pragma once
extern volatile float g_value;
template <int N> __declspec(noinline) void shared_scale(float x) { g_value = x * 3.5f + (float)N; }
inline auto make_shared_lambda() { return [](float x) { g_value = x * 1.5f + 2.25f; }; }
using SharedLambda = decltype(make_shared_lambda());

// The SSE2 copy of the trial program (compiled with /arch:SSE2); CASE chooses what is wrong with it.
#include "shared.h"
extern "C" int _fltused = 0;
volatile float g_value = 1.0f;
#if CASE == 6
void (SharedLambda::*volatile g_member)(float) const;
#endif
namespace midibn_sse2 {
// The same code as shared_scale<7>: the linker folds the two into one address with two names.
__declspec(noinline) void own_scale(float x) { g_value = x * 3.5f + 7.0f; }
void run()
{
    float a = g_value;
    auto inner = [](float x) { g_value = x * 2.5f + 0.125f; };
    auto outer = [&](float x) { inner(x); g_value = g_value * a + 1.0f; };   // it alone calls the inner one
    outer(a);
#if CASE == 2 || CASE == 3
    make_shared_lambda()(a);
#endif
#if CASE == 5
    own_scale(a); shared_scale<7>(a);
#endif
#if CASE == 6
    g_member = &SharedLambda::operator();   // the address is taken, but only by the SSE2 copy
#endif
}
}

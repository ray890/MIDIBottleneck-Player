// The plain part of the trial program (compiled with /arch:IA32).
#include "shared.h"
namespace midibn_sse2 { void run(); }
#if CASE == 3
typedef void (SharedLambda::*Member)(float) const;
volatile int g_index;
Member g_table[] = { &SharedLambda::operator() };   // the address stored in a data table (not const: the compiler would call directly)
#endif
#if CASE == 4
__declspec(noinline) float plain_with_sse(float x) { __asm { movss xmm0, x
    mulss xmm0, xmm0
    movss x, xmm0 } return x; }
#endif
extern "C" int start()
{
    midibn_sse2::run();
#if CASE == 2
    make_shared_lambda()(g_value);
#endif
#if CASE == 3
    (SharedLambda(make_shared_lambda()).*g_table[g_index])(g_value);
#endif
#if CASE == 4
    g_value = plain_with_sse(g_value);
#endif
#if CASE == 5
    shared_scale<7>(g_value);
#endif
    return 0;
}

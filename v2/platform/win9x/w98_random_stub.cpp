// Windows 98 SE fork only: keeps libstdc++'s random.o out of the program.
//
// Nothing in the player (or its core) uses std::random_device. The only reference comes from a dead instantiation inside
// libstdc++'s own cow-string-inst.o, which makes the linker pull in random.o: that file carries RDRAND/RDSEED/CPUID code
// (guarded at run time, never reached) and imports rand_s from msvcrt (not in the Windows 98 C library). Defining the
// members here means random.o is never pulled in, so the finished program contains no CPUID, RDRAND, RDSEED or CMOV at all.
// If anything ever did call them, the program stops at once instead of continuing with invented random numbers.
#include <cstdlib>
#include <random>
#include <string>

namespace std _GLIBCXX_VISIBILITY(default)
{
void random_device::_M_init(const std::string&) { std::abort(); }
void random_device::_M_init_pretr1(const std::string&) { std::abort(); }
void random_device::_M_fini() {}
random_device::result_type random_device::_M_getval() { std::abort(); }
random_device::result_type random_device::_M_getval_pretr1() { std::abort(); }
double random_device::_M_getentropy() const noexcept { return 0.0; }
void random_device::_M_init(const char*, size_t) { std::abort(); }
}

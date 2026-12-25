// Windows 98 i586 parity test program only: strong definition of __atomic_is_lock_free.
// Linking midibn-parity-9x failed with "undefined reference to __atomic_is_lock_free" because the weak copy in
// platform/win9x/w98_atomic64_probe.cpp is not picked up by the linker (a COFF weak external whose fallback section
// is not kept). capability_probe.cpp calls std::atomic<int64_t>::is_lock_free(); 8-byte atomics here are our own
// functions with a lock fallback, so they are reported as not lock-free, as the weak copy does. Not used by the 386
// build (its w386_atomic.cpp defines the real one) and not part of any player.
extern "C" bool __atomic_is_lock_free(unsigned, const volatile void*)
{
    return false;
}

// the receiving program. Started only by midiproc-send: midiproc-helper <mapping name> <event name> <sender's process id>
#include "midiproc_shared.h"
using namespace midiproc;

static DWORD WINAPI life_limit(void* seconds)
{
    Sleep(static_cast<DWORD>(reinterpret_cast<uintptr_t>(seconds)) * 1000);
    TerminateProcess(GetCurrentProcess(), 9);
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);   // a crash ordered by the test shows no window
    if (argc != 4) { fprintf(stderr, "ERROR: started by midiproc-send only\n"); return 2; }
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, argv[1]);
    HANDLE wake = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, argv[2]);
    HANDLE sender = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(_wtoi(argv[3])));
    Shared* s = map ? static_cast<Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
    if (!s || !wake || !sender || s->magic != kMagic) { fprintf(stderr, "ERROR: shared memory not found\n"); return 2; }
    CloseHandle(CreateThread(nullptr, 0, life_limit, reinterpret_cast<void*>(static_cast<uintptr_t>(s->settings.lifeSeconds)), 0, nullptr));
    MadeUpOutput output;
    output.init(&s->settings, &s->results);
    SendEntry volatile entry = made_up_send;
    s->bits = sizeof(void*) * 8;
    const uint64_t spinTicks = s->settings.ticksPerSecond / 20000;   // 50 microseconds of looking before going to sleep
    const bool spinOnly = s->settings.spinOnly != 0;
    s->ready.store(1);
    uint32_t tail = s->tail.load();
    for (;;) {
        uint32_t head = s->head.load(std::memory_order_acquire);
        if (head == tail) {
            const uint64_t until = __rdtsc() + spinTicks;
            for (int looks = 0;; ++looks) {
                head = s->head.load(std::memory_order_acquire);
                if (head != tail) break;
                if (s->stop.load(std::memory_order_acquire)) return 0;
                if (!spinOnly && __rdtsc() >= until) break;
                if (spinOnly && (looks & 0xFFFFF) == 0xFFFFF && WaitForSingleObject(sender, 0) == WAIT_OBJECT_0) return 0;
                _mm_pause();
            }
            if (head == tail) {
                s->sleeping.store(1);   // sequentially consistent: the sender stores head, then reads this
                if (s->head.load() == tail && !s->stop.load()) {
                    HANDLE both[2] = { wake, sender };
                    if (WaitForMultipleObjects(2, both, FALSE, 1000) == WAIT_OBJECT_0 + 1) return 0;   // the sender is gone
                }
                s->sleeping.store(0);
                continue;
            }
        }
        while (tail != head) {
            const Entry e = s->ring[tail & (kRingEntries - 1)];
            entry(&output, e.message, e.stamp, e.lateTicks);
            s->tail.store(++tail, std::memory_order_release);
        }
    }
}

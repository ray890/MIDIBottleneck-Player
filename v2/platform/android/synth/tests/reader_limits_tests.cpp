// host tests, no synth needed. Run by reader_tests.bat.
//  1. a WAV whose length field is 0xFFFFFFFF (written to a pipe) is read, in 32-bit programs too;
//  2. a message's 32-bit stamp after a long wait (the clock is made up, nothing waits): never held back for more than a second.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../sfz_to_sf2.h"
#include "../timed_event_queue.h"

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static std::vector<uint8_t> wav(uint32_t riff_size, uint32_t data_size)
{
    std::vector<uint8_t> b;
    const auto s = [&](const char* t) { b.insert(b.end(), t, t + 4); };
    const auto n = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    s("RIFF"); n(riff_size, 4); s("WAVE");
    s("fmt "); n(16, 4); n(1, 2); n(1, 2); n(44100, 4); n(88200, 4); n(2, 2); n(16, 2);
    s("data"); n(data_size, 4);
    for (int i = 0; i < 100; ++i) n(static_cast<uint32_t>(i * 7), 2);
    return b;
}

int main()
{
    std::printf("%d-bit\n", static_cast<int>(sizeof(void*) * 8));
    const uint32_t sizes[] = {236, 0xFFFFFFFFu, 0xFFFFFFF8u, 0xFFFFFFF7u, 0x7FFFFFFFu};
    for (uint32_t size : sizes) {
        midibn::sfz::Wave w; std::string e;
        const bool ok = midibn::sfz::read_wav(wav(size, size == 236 ? 200u : 0xFFFFFFFFu), w, e);
        if (!ok) std::printf("  length field %08X: %s\n", static_cast<unsigned>(size), e.c_str());
        CHECK(ok && w.frames == 100 && w.pcm[99] == 99 * 7);
    }
    midibn::sfz::Wave none; std::string e;
    CHECK(!midibn::sfz::read_wav(wav(20, 200), none, e));   // a length that ends before the sound: refused, as before

    // stamps: every age from 0 to 80 minutes in steps of about 7 s, at clocks on both sides of a turn of the 32 bits
    const int64_t clocks[] = {5000000000LL, (3LL << 32) - 1000, (3LL << 32) + 1000, (1LL << 40) + 12345};
    int64_t worst_ahead = 0;
    for (int64_t now : clocks) {
        for (int64_t age = 0; age <= 80LL * 60 * 1000000; age += 6999989) {
            const int64_t sent = now - age;
            const int64_t got = midibn::android::stamp_on_clock(static_cast<uint32_t>(sent), now);
            if (got - now > worst_ahead) worst_ahead = got - now;
            if (age <= (int64_t(1) << 32) - 1000001) CHECK(got == sent);   // exact up to 71.6 minutes less a second
        }
        // the queue itself: a message that waited 36, 50 and 71 minutes is still in front and due
        for (int64_t minutes : {36, 50, 71}) {
            midibn::android::TimedEventQueue q(1024);
            const uint8_t off[3] = {0x80, 60, 0};
            CHECK(q.push(static_cast<uint32_t>(now - minutes * 60000000), off, 3));
            uint32_t ts = 0; size_t length = 0;
            CHECK(q.front(ts, length) && length == 3 && midibn::android::stamp_on_clock(ts, now) == now - minutes * 60000000);
        }
    }
    CHECK(worst_ahead <= 1000000);
    std::printf("%d checks, %d failures\n%s\n", checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

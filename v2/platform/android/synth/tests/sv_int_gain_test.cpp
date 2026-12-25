// compares the whole-number volume ramp (sv_int_gain.h, Windows 9x builds) with the float ramp it replaces
// (SonivoxSynth::apply_gain, copied below). Every 16-bit value through many gain pairs; prints the largest difference and the
// share of samples that differ. Exit 0 when no sample differs by more than 1.
// Build (WSL): i586-w64-mingw32-g++ -O2 -march=i486 -std=c++17 -I.. sv_int_gain_test.cpp -o sv-int-gain-test.exe -static
#include "sv_int_gain.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

static void float_ramp(int16_t* out, size_t frames, size_t ch, float from, float to)
{
    const size_t total = frames * ch;
    for (size_t i = 0; i < total; ++i) {
        const float g = from + (to - from) * static_cast<float>(i / ch + 1) / static_cast<float>(frames);
        float v = static_cast<float>(out[i]) * g;
        v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
        out[i] = static_cast<int16_t>(v < 0 ? v - 0.5f : v + 0.5f);
    }
}

int main()
{
    const float gains[] = {0.0f, 0.01f, 0.1f, 0.25f, 0.3333f, 0.5f, 0.707f, 0.75f, 0.9f, 0.99f, 1.0f, 1.12f, 1.5f, 2.0f, 3.98f};
    const size_t frame_counts[] = {128, 441, 1024, 2205, 4410};
    unsigned long long n = 0, diff = 0; int maxd = 0;
    for (float a : gains) for (float b : gains) for (size_t frames : frame_counts) {
        std::vector<int16_t> x(frames * 2), y;
        for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<int16_t>(static_cast<int32_t>((i * 40503u + 12345u) & 0xFFFFu) - 32768);
        if (frames == 4410) for (size_t i = 0; i < 65536 && i < x.size(); ++i) x[i] = static_cast<int16_t>(static_cast<int32_t>(i * 15) - 32768);
        y = x;
        float_ramp(x.data(), frames, 2, a, b);
        sv_int_gain_ramp(y.data(), frames, 2, static_cast<int32_t>(a * 65536.0 + 0.5), static_cast<int32_t>(b * 65536.0 + 0.5));
        for (size_t i = 0; i < x.size(); ++i) {
            const int d = std::abs(static_cast<int>(x[i]) - static_cast<int>(y[i]));
            ++n; if (d) ++diff; if (d > maxd) maxd = d;
        }
    }
    std::printf("samples %llu, differing %llu (%.3f %%), largest difference %d\n", n, diff, 100.0 * diff / n, maxd);
    return maxd <= 1 ? 0 : 1;
}

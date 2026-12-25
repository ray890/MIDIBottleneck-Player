// Test of a fault found in the second review of the Windows parts: a KDMAPI program that leaves out repeated status bytes.
// OmniMIDI (whose interface KDMAPI is) puts the byte back for every message, so such programs play there; our bridge must do the same.
// The bridge DLL's own source is compiled in and its exported functions are called, on a private name for this run: the real synth app is
// never reached, nothing sounds, nothing is installed.      exit 0 = pass, 1 = fail, 2 = could not run
#include "../../synths/kdmapi-bridge/bridge_dll.cpp"
#include "ring_host.h"

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <vector>

namespace {
int g_failures = 0, g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

struct Sink : Delivery {
    std::mutex m;
    std::vector<std::vector<uint8_t>> got;
    bool can_take(size_t) override { return true; }
    bool deliver(const uint8_t* b, size_t n, uint64_t) override { std::lock_guard<std::mutex> g(m); got.emplace_back(b, b + n); return true; }
    size_t times(std::vector<uint8_t> what) { std::lock_guard<std::mutex> g(m); size_t n = 0; for (auto& e : got) if (e == what) ++n; return n; }
    bool wait(std::vector<uint8_t> what)
    {
        for (int i = 0; i < 500; ++i) { if (times(what)) return true; Sleep(2); }
        return false;
    }
};
} // namespace

int main()
{
    static wchar_t prefix[96];
    _snwprintf_s(prefix, 96, _TRUNCATE, L"Local\\MBReviewWin2-%lu", GetCurrentProcessId());
    g_prefix = prefix;
    Sink sink;
    RingHost host(prefix);
    std::string err;
    if (!host.create(L"C:\\none", err)) { std::printf("ERROR: %s\n", err.c_str()); return 2; }
    host.start(&sink);
    if (!InitializeKDMAPIStream()) { std::printf("ERROR: the bridge did not open\n"); return 2; }
    SendDirectData(0x00643C90);                 // note 60 on; the known good case
    CHECK(sink.wait({ 0x90, 60, 100 }));
    SendDirectData(0x643E);                     // note 62 on, status byte left out
    CHECK(sink.wait({ 0x90, 62, 100 }));
    SendDirectData(0xF8);                       // a real-time message does not end the series
    SendDirectDataNoBuf(0x003C);                // note 60 off (velocity 0)
    CHECK(sink.wait({ 0x90, 60, 0 }));
    SendDirectData(0x05C1);                     // program change, then another one
    SendDirectData(0x07);
    CHECK(sink.wait({ 0xC1, 7 }));
    SendDirectData(0xF6);                       // another system message ends the series: what follows has no meaning and is not played
    SendDirectData(0x0A);
    SendDirectData(0x00403C90);
    CHECK(sink.wait({ 0x90, 60, 64 }));
    CHECK(sink.times({ 0xC1, 10 }) == 0);
    CHECK(TerminateKDMAPIStream());
    host.stop();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

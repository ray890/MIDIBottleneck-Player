// midibn-bank-room-tests: replacing a loaded soundfont by one that does not fit beside it (DlsBank::load_making_room),
// in the shared code while a synth renders, and through the Windows or Linux player's own output. Shared by both builds.
// The free memory is pretended: a fixed amount minus what this process really holds, so nothing fills the PC's memory and a load only
// "fits" when the old bank's memory was truly given back.
// Usage: midibn-bank-room-tests <folder>   the folder holds a.sf2 b.sf2 c.sf2 big.sf2 bigdls.sf2 (bank_room_run.js makes them and runs this).
// Last line: "RESULT OK", "RESULT FAIL <n>", or "RESULT ERROR <reason>" (could not run).
#ifdef _WIN32
#include "sonivox_win_output.h"
#include <windows.h>
#include <psapi.h>
typedef midibn::synths::SonivoxWinOutput Output;
static std::wstring wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }
#else
#include "sonivox_linux_output.h"
#include <sys/resource.h>
#include <unistd.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
typedef midibn::synths::SonivoxLinuxOutput Output;
static std::string wide(const std::string& s) { return s; }
#endif
#include <atomic>
#include <cstdio>
#include <fstream>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>
#include "dls_bank.h"
#include "sonivox_synth.h"

using midibn::android::DlsBank;
using midibn::android::SonivoxSynth;
namespace sf2 = midibn::sf2;

static int g_fail = 0, g_checks = 0;
#define CHECK(c, what) do { ++g_checks; if (!(c)) { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, what); } } while (0)

static uint64_t held()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX m = {}; m.cb = sizeof(m);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof(m));
    return m.PrivateUsage;
#else
    unsigned long long pages = 0, resident = 0;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) { if (std::fscanf(f, "%llu %llu", &pages, &resident) != 2) resident = 0; std::fclose(f); }
    return resident * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
#endif
}
// What is held before a test. Memory that Linux's C library still keeps from earlier tests is given back first: the loader does the same
// later, and a figure that included it would make the free memory look larger than it is.
static uint64_t held_at_start()
{
#ifdef __GLIBC__
    malloc_trim(0);
#endif
    return held();
}
static uint64_t g_base = 0;
const uint64_t kMB = 1u << 20;
static uint64_t g_total = 168 * kMB;   // 128 MB is the budget's margin, so 40 MB for sounds
static uint64_t pretend_free() { const uint64_t h = held(), used = h > g_base ? h - g_base : 0; return used + 1 < g_total ? g_total - used : 1; }

static std::string g_dir;
static bool load_file(DlsBank& bank, const std::string& file, DlsBank::LoadMode mode, std::string& error)
{
    std::shared_ptr<std::ifstream> f = std::make_shared<std::ifstream>(g_dir + file, std::ios::binary | std::ios::ate);
    if (!*f) { error = "The file could not be opened."; return false; }
    const uint64_t size = static_cast<uint64_t>(f->tellg());
    const sf2::ReadAtFn at = [f](uint64_t o, void* b, size_t n) -> bool { f->clear(); f->seekg(static_cast<std::streamoff>(o)); return bool(f->read(static_cast<char*>(b), static_cast<std::streamsize>(n))); };
    if (file.size() > 4 && file.substr(file.size() - 4) == ".dls") return bank.load_image(sf2::whole_file_image(size), at, file, error, mode);
    return bank.load_sf2(at, size, file, error, 0, mode);
}
static bool swap_to(DlsBank& bank, const std::string& file, const std::string& old, std::string& error, DlsBank::RoomResult& r)
{
    return bank.load_making_room([&](DlsBank::LoadMode m, std::string& e) { return load_file(bank, file, m, e); },
                                 [&](std::string& e) { return load_file(bank, old, DlsBank::kWhatFits, e); }, error, &r);
}

// A synth that renders all the time on its own thread, as the audio thread does, with a note going on and off.
struct Player {
    SonivoxSynth synth;
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> loud{0}, blocks{0};
    std::thread t;
    bool start(std::string& e)
    {
        if (!synth.init(e)) return false;
        t = std::thread([this] {
            std::vector<int16_t> out(256 * 2);
            for (uint64_t i = 0; !stop.load(); ++i) {
                const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0};
                if (i % 16 == 0) (void)synth.push(on, 3);
                if (i % 16 == 12) (void)synth.push(off, 3);
                synth.render(out.data(), 256);
                for (int16_t v : out) if (v > 200 || v < -200) { ++loud; break; }
                ++blocks;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        return true;
    }
    // Voices left 3 s of sound after the last note-off: 0 unless a note hangs. Then the same with an organ note of the built-in sounds: the
    // other notes here end by themselves within that time, so they alone could not show a hanging one. Messages reach the synth through a
    // thread of its own: the first 300 blocks pause, else 560 blocks could be over before that thread had its turn (12-25: 1 of 41 runs).
    uint32_t finish()
    {
        stop = true; t.join();
        const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0}, organ[2] = {0xC0, 16};
        std::vector<int16_t> out(256 * 2);
        const auto play = [&](int blocks, bool pause) {
            for (int i = 0; i < blocks; ++i) { synth.render(out.data(), 256); if (pause) std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
            return static_cast<uint32_t>(synth.stats().voices);
        };
        (void)synth.push(off, 3);
        (void)play(300, true);
        uint32_t v = play(260, false);
        synth.settings().dls.clear();
        (void)play(20, true);
        (void)synth.push(organ, 2); (void)synth.push(on, 3);
        if (play(300, true) == 0 || play(260, false) == 0) { std::printf("  the organ note does not go on sounding\n"); v += 1000; }
        (void)synth.push(off, 3);
        (void)play(300, true);
        v += play(260, false);
        synth.shutdown();
        return v;
    }
};

static void shared_tests(bool playing)
{
    std::printf("shared code, %s\n", playing ? "while playing" : "no synth open");
    Player p;
    std::string e;
    if (playing && !p.start(e)) { CHECK(false, "the synth starts"); return; }
    std::this_thread::sleep_for(std::chrono::milliseconds(playing ? 200 : 0));
    g_base = held_at_start();   // with the synth running: its own tables do not count as banks
    DlsBank& bank = p.synth.settings().dls;
    DlsBank::RoomResult r;
    CHECK(swap_to(bank, "a.sf2", "", e, r) && bank.notice().empty(), "a (15 MB) loads whole with nothing loaded");
    CHECK(swap_to(bank, "b.sf2", "a.sf2", e, r) && r == DlsBank::kNoRoomNeeded && bank.name() == "b.sf2" && bank.notice().empty(), "fits beside the old one: loads as before, nothing let go");
    for (int i = 0; i < 4; ++i) {
        CHECK(swap_to(bank, "c.sf2", bank.name(), e, r) && r == DlsBank::kRoomMade && bank.name() == "c.sf2" && bank.notice().empty(), "c (30 MB) fits only after letting go: loads whole");
        if (!bank.notice().empty()) std::printf("  notice: %s\n", bank.notice().substr(0, 60).c_str());
    }
    CHECK(!swap_to(bank, "big.sf2", "c.sf2", e, r) && r == DlsBank::kOldBack && bank.name() == "c.sf2" && bank.notice().empty(), "big (48 MB) never fits: the old one is back, whole");
    CHECK(e.find(DlsBank::kNoMemory) == 0, "the reason names the memory");
    CHECK(!swap_to(bank, "bad.sf2", "c.sf2", e, r) && r == DlsBank::kNoRoomNeeded && bank.name() == "c.sf2", "a damaged file: the old one was never touched");
    CHECK(!swap_to(bank, "big.sf2", "gone.sf2", e, r) && r == DlsBank::kOldLost && !bank.loaded(), "never fits and the old file is gone: built-in sounds");
    // DLS: too large only when it is larger than all the free memory (168 MB pretended)
    CHECK(swap_to(bank, "big1.dls", "", e, r), "a 96 MB DLS bank loads");
    CHECK(swap_to(bank, "big2.dls", "big1.dls", e, r) && r == DlsBank::kRoomMade && bank.name() == "big2.dls", "a second 96 MB DLS bank fits only after letting go");
    CHECK(!swap_to(bank, "big.sf2", "big2.dls", e, r) && r == DlsBank::kOldBack && bank.name() == "big2.dls", "an SF2 that never fits: the old DLS bank is back");
    CHECK(swap_to(bank, "a.sf2", "big2.dls", e, r) && bank.name() == "a.sf2" && bank.notice().empty(), "an SF2 after a DLS bank");
    // the user chooses the built-in sounds while the load runs, at each of the two later steps
    CHECK(!bank.load_making_room([&](DlsBank::LoadMode m, std::string& x) { if (m == DlsBank::kWhatFits) bank.clear(); return load_file(bank, "c.sf2", m, x); },
        [&](std::string& x) { return load_file(bank, "a.sf2", DlsBank::kWhatFits, x); }, e, &r) && r == DlsBank::kBuiltInChosen && !bank.loaded(), "built-in chosen during the second try wins");
    CHECK(swap_to(bank, "a.sf2", "", e, r), "a again");
    CHECK(!bank.load_making_room([&](DlsBank::LoadMode m, std::string& x) { return load_file(bank, "big.sf2", m, x); },
        [&](std::string& x) { bank.clear(); return load_file(bank, "a.sf2", DlsBank::kWhatFits, x); }, e, &r) && r == DlsBank::kBuiltInChosen && !bank.loaded(), "built-in chosen while the old one comes back wins");
    if (playing) {
        // The made-up soundfonts are silent, so this listens to the built-in sounds. A note pressed before the last swap stays silent; the
        // next press is up to 16 blocks away, and on Windows a block lasts about 16 ms here. So it listens for 64 blocks (four notes), not for
        // a time: 300 ms were 19 to 21 blocks, and fewer on a busy PC (5 of 14 runs failed so).
        const uint64_t from = p.blocks;
        for (int i = 0; i < 3000 && p.blocks < from + 32; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const uint64_t loud = p.loud;
        for (int i = 0; i < 3000 && p.blocks < from + 64; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(p.blocks >= from + 64, "the synth goes on rendering after all the swaps");
        std::printf("  blocks rendered %llu, with sound %llu\n", static_cast<unsigned long long>(p.blocks.load()), static_cast<unsigned long long>(p.loud.load()));
        CHECK(p.loud > loud, "it still sounds after all the swaps");
        CHECK(swap_to(bank, "a.sf2", "", e, r), "a once more");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(p.finish() == 0, "no note hangs");
    }
    bank.clear();
}

// One note pressed straight after a swap, while another is held: it sounds, every time, with the built-in sounds as with a soundfont let go.
static void first_note_tests()
{
    std::printf("the first note after a swap\n");
    SonivoxSynth synth;
    std::string e;
    if (!synth.init(e)) { CHECK(false, "the synth starts"); return; }
    DlsBank& bank = synth.settings().dls;
    std::vector<int16_t> out(256 * 2);
    const auto blocks_to_sound = [&](int most) -> int {   // -1: none of them sounds
        for (int i = 0; i < most; ++i) {
            synth.render(out.data(), 256);
            for (int16_t v : out) if (v > 200 || v < -200) return i;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return -1;
    };
    const uint8_t on[3] = {0x90, 60, 100}, off[3] = {0x80, 60, 0}, held_note[3] = {0x90, 64, 100}, held_off[3] = {0x80, 64, 0};
    int lost = 0, most = 0, not_silent = 0;
    for (int i = 0; i < 20; ++i) {
        // every fourth time a large DLS file (96 MB)
        if (!load_file(bank, i % 4 == 3 ? "big1.dls" : "a.sf2", DlsBank::kWhatFits, e)) { CHECK(false, "the soundfont loads"); return; }
        (void)synth.push(held_note, 3);
        (void)blocks_to_sound(8);                       // the soundfont is put in; the note is held in it
        if (blocks_to_sound(8) != -1) ++not_silent;     // the made-up soundfont is silent, so what sounds below is the new note
        bank.clear();
        (void)synth.push(on, 3);
        const int n = blocks_to_sound(200);
        if (n < 0) ++lost; else if (n > most) most = n;
        (void)synth.push(off, 3); (void)synth.push(held_off, 3);
        for (int k = 0; k < 400; ++k) synth.render(out.data(), 256);
    }
    std::printf("  20 swaps: %d first notes lost, the latest came %d blocks after its press\n", lost, most);
    CHECK(not_silent == 0, "the soundfont in use before the swap was silent");
    CHECK(lost == 0, "the first note after a swap sounds");
    CHECK(synth.stats().voices == 0, "no note hangs");
    synth.shutdown();
}

static void output_tests()
{
    std::printf("the player's output\n");
    std::unique_ptr<Output> o(new Output);
    std::string e;
    CHECK(o->select_dls_file(wide(g_dir + "a.sf2"), e) && o->live().note.empty(), "a loads whole");
    CHECK(o->select_dls_file(wide(g_dir + "c.sf2"), e) && o->live().note.empty() && o->bank_name() == "c.sf2", "c loads whole after letting a go");
    CHECK(!o->select_dls_file(wide(g_dir + "big.sf2"), e) && o->bank_name() == "c.sf2" && o->live().note.empty(), "big fails, c stays the choice");
    CHECK(e.find("was loaded again.") != std::string::npos, "the message says the old one is back");
    std::printf("  message: %s\n", e.c_str());
    (void)o->open(0);   // the bank is loaded before the sound device is asked for, so whether that opens does not matter
    CHECK(o->live().note.empty(), "the synth's start with the same bank still held loads it whole");
    if (!o->live().note.empty()) std::printf("  note: %s\n", o->live().note.substr(0, 90).c_str());
    (void)o->close();
    { std::ifstream in(g_dir + "a.sf2", std::ios::binary); std::ofstream out(g_dir + "temp.sf2", std::ios::binary); out << in.rdbuf(); }
    CHECK(o->select_dls_file(wide(g_dir + "temp.sf2"), e), "a copy loads");
    std::remove((g_dir + "temp.sf2").c_str());
    CHECK(!o->select_dls_file(wide(g_dir + "big.sf2"), e) && o->bank_name() == "Built-in sounds (the chosen bank could not be loaded)", "big fails and the old file is gone: built-in sounds, said so");
    std::printf("  message: %s\n", e.c_str());
    CHECK(o->select_dls_file(wide(g_dir + "a.sf2"), e) && o->bank_name() == "a.sf2" && o->live().note.empty(), "the next choice is clean again");
}

// Really little memory: the system itself refuses to give this process more than extra bytes beyond what it holds now (0: no limit).
static bool cap_memory(uint64_t extra)
{
#ifdef _WIN32
    static HANDLE job = nullptr;
    if (!job && (!(job = CreateJobObjectW(nullptr, nullptr)) || !AssignProcessToJobObject(job, GetCurrentProcess()))) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION l = {};
    if (extra) { l.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY; l.ProcessMemoryLimit = static_cast<SIZE_T>(held() + extra); }
    return SetInformationJobObject(job, JobObjectExtendedLimitInformation, &l, sizeof(l)) != 0;
#else
    unsigned long long pages = 0;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) { if (std::fscanf(f, "%llu", &pages) != 1) pages = 0; std::fclose(f); }
    rlimit l;
    if (!pages || getrlimit(RLIMIT_AS, &l) != 0) return false;
    l.rlim_cur = extra ? static_cast<rlim_t>(pages * sysconf(_SC_PAGESIZE) + extra) : l.rlim_max;
    return setrlimit(RLIMIT_AS, &l) == 0;
#endif
}

// The free memory reads as plenty, but the system refuses. The message must name the soundfont's own size, not that of the last smaller
// try, and the smaller tries must leave room for the rest of the program.
static void refused_tests()
{
    std::printf("the system refuses the memory\n");
    const uint64_t total = g_total;
    g_total = 4096 * kMB; g_base = held_at_start();
    DlsBank bank;
    std::string e;
    if (!cap_memory(20 * kMB)) { CHECK(false, "the memory limit could be set"); return; }
    const bool loaded = load_file(bank, "big.sf2", DlsBank::kWhatFits, e);
    std::unique_ptr<char[]> rest(new (std::nothrow) char[8 * kMB]);
    (void)cap_memory(0);
    std::printf("  message: %s\n", e.c_str());
    CHECK(!loaded, "a 48 MB soundfont does not load in 20 MB");
    CHECK(e.find("it needs about 46 MB") != std::string::npos, "the message names the whole soundfont's size");
    CHECK(rest != nullptr, "8 MB are left for the rest of the program");
    // many instruments: the smaller tries leave some out, and the last one's size is a few MB
    if (!cap_memory(6 * kMB)) { CHECK(false, "the memory limit could be set"); return; }
    const bool parts = load_file(bank, "c.sf2", DlsBank::kWhatFits, e);
    (void)cap_memory(0);
    std::printf("  message: %s\n", e.c_str());
    CHECK(!parts && e.find("it needs about 30 MB") != std::string::npos, "a 30 MB soundfont of many instruments is named with its whole size");
    g_total = total;
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("RESULT ERROR usage: midibn-bank-room-tests <folder>\n"); return 2; }
    g_dir = std::string(argv[1]) + "/";
    for (const char* n : {"a.sf2", "b.sf2", "c.sf2", "big.sf2", "bigdls.sf2"})
        if (!std::ifstream(g_dir + n)) { std::printf("RESULT ERROR missing %s\n", n); return 2; }
    sf2::set_available_memory_for_tests(&pretend_free);
    refused_tests();   // first: later, memory kept from the other tests would get round the limit on Linux
    { std::ofstream(g_dir + "bad.sf2", std::ios::binary) << "RIFF1234sfbk and nothing useful after it"; }
    {   // two DLS files, written from the same SF2 in pieces
        std::ifstream f(g_dir + "bigdls.sf2", std::ios::binary | std::ios::ate);
        const uint64_t size = static_cast<uint64_t>(f.tellg());
        const sf2::ReadAtFn at = [&](uint64_t o, void* b, size_t n) -> bool { f.clear(); f.seekg(static_cast<std::streamoff>(o)); return bool(f.read(static_cast<char*>(b), static_cast<std::streamsize>(n))); };
        sf2::DlsImage img; std::string e;
        if (!sf2::convert_file_to_image(at, size, img, e)) { std::printf("RESULT ERROR no DLS: %s\n", e.c_str()); return 2; }
        std::ofstream d1(g_dir + "big1.dls", std::ios::binary), d2(g_dir + "big2.dls", std::ios::binary);
        std::vector<char> buf(kMB);
        for (uint64_t o = 0; o < img.size; o += buf.size()) {
            const size_t n = static_cast<size_t>(img.size - o < buf.size() ? img.size - o : buf.size());
            if (!img.read(at, o, buf.data(), n)) { std::printf("RESULT ERROR no DLS\n"); return 2; }
            d1.write(buf.data(), static_cast<std::streamsize>(n)); d2.write(buf.data(), static_cast<std::streamsize>(n));
        }
    }
    shared_tests(false);
    shared_tests(true);
    first_note_tests();
    g_base = held_at_start() + 12 * kMB;
    output_tests();
    std::printf("%d checks\n", g_checks);
    if (g_fail) { std::printf("RESULT FAIL %d\n", g_fail); return 1; }
    std::printf("RESULT OK\n");
    return 0;
}

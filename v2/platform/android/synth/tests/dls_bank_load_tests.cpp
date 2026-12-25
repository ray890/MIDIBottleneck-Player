// DlsBank and Sonivox's DLS reader on a PC, with a made-up silent soundfont. Built and run by reader_tests.bat.
//   dlsload <soundfont made by tools/make-multi-sf2.js>      exit 0 passed, 1 failed, 2 could not run
// 1. The "loaded in part" words belong to their bank: a second thread never sees the bank without them, nor the words without a bank.
// 2. A chunk whose stated length goes far past the end of the file: no position outside the file is asked for, and the instruments that load
//    are found where a MIDI player looks. (Such a length on the instrument list or an instrument: the parser refuses the bank.)
#include <atomic>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>
#include "dls_bank.h"
#include "sf2_to_dls.h"
extern "C" {
#include "eas_data.h"
void* MIDIBN_ParseDLS(int (*readAt)(void*, void*, int, int), int (*sizeOf)(void*), void* handle, EAS_RESULT* pResult);
void MIDIBN_ReleaseDLS(void* dls);
}
namespace sf2 = midibn::sf2;
using midibn::android::DlsBank;

static int checks = 0, failures = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

typedef std::vector<uint8_t> Bytes;
static int outside = 0;   // reads that began before the file
static int bytes_size(void* h) { return static_cast<int>(static_cast<Bytes*>(h)->size()); }
static int bytes_read(void* h, void* out, int at, int n)
{
    const Bytes& b = *static_cast<Bytes*>(h);
    const int size = static_cast<int>(b.size());
    if (at < 0) ++outside;
    if (at < 0 || n < 0 || at >= size) return 0;
    if (n > size - at) n = size - at;
    std::memcpy(out, &b[at], n);
    return n;
}
// where every instrument of the bank is looked for; empty = not loaded
static std::vector<unsigned> places(Bytes b)
{
    std::vector<unsigned> v;
    EAS_RESULT r = EAS_SUCCESS;
    S_DLS* d = static_cast<S_DLS*>(MIDIBN_ParseDLS(bytes_read, bytes_size, &b, &r));
    if (!d) return v;
    for (unsigned i = 0; i < d->numDLSPrograms; ++i) v.push_back(d->pDLSPrograms[i].locale);
    MIDIBN_ReleaseDLS(d);
    return v;
}
static size_t list_at(const Bytes& b, const char* type, size_t from = 0)
{
    for (size_t i = from; i + 12 <= b.size(); ++i) if (!std::memcmp(&b[i], "LIST", 4) && !std::memcmp(&b[i + 8], type, 4)) return i;
    return 0;
}
static Bytes with_length(Bytes b, size_t at, uint32_t n) { for (int k = 0; k < 4; ++k) b[at + 4 + k] = static_cast<uint8_t>(n >> (8 * k)); return b; }
static Bytes one_chunk(const char* id, const Bytes& body)
{
    Bytes o(id, id + 4); const uint32_t n = static_cast<uint32_t>(body.size());
    for (int k = 0; k < 4; ++k) o.push_back(static_cast<uint8_t>(n >> (8 * k)));
    o.insert(o.end(), body.begin(), body.end()); if (n & 1) o.push_back(0);
    return o;
}

int main(int argc, char** argv)
{
    std::ifstream f(argc > 1 ? argv[1] : "", std::ios::binary);
    if (!f) { std::printf("RESULT: ERROR no soundfont\n"); return 2; }
    const Bytes font((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const sf2::ReadAtFn source = sf2::memory_source(font.data(), font.size());
    std::string error;

    {   // 1: a small budget, so it loads in part; the other thread chooses the built-in sounds in every second round
        DlsBank bank;
        CHECK(bank.load_sf2(source, font.size(), "part.sf2", error, 200000));
        if (bank.notice().empty()) { std::printf("RESULT: ERROR the soundfont did not load in part: %s\n", error.c_str()); return 2; }
        CHECK(bank.load_sf2(source, font.size(), "whole.sf2", error, 64u << 20) && bank.notice().empty());
        CHECK(bank.load_sf2(source, font.size(), "part.sf2", error, 200000) && !bank.notice().empty());
        bank.clear(); CHECK(bank.notice().empty());
        int bare = 0, orphan = 0, seen = 0;
        for (int round = 0; round < 400; ++round) {
            std::atomic<bool> ready(false), done(false);
            std::thread other([&] {
                ready = true;
                while (!bank.loaded() && !done) {}
                if (round & 1) { bank.clear(); return; }
                if (bank.loaded()) { ++seen; if (bank.notice().empty()) ++bare; }
            });
            while (!ready) {}
            if (!bank.load_sf2(source, font.size(), "part.sf2", error, 200000)) ++failures;
            done = true; other.join();
            if ((round & 1) && !bank.notice().empty()) ++orphan;
            bank.clear();
        }
        std::printf("  400 rounds: %d looks; a bank without its words %d times, words without a bank %d times\n", seen, bare, orphan);
        CHECK(seen > 0); CHECK(bare == 0); CHECK(orphan == 0);
    }
    {   // 2
        sf2::DlsImage img;
        if (!sf2::convert_file_to_image(source, font.size(), img, error)) { std::printf("RESULT: ERROR %s\n", error.c_str()); return 2; }
        Bytes dls(static_cast<size_t>(img.size));
        if (!img.read(source, 0, dls.data(), dls.size())) { std::printf("RESULT: ERROR image\n"); return 2; }
        const std::vector<unsigned> right = places(dls);
        CHECK(right.size() == 129 && (right[0] >> 16) >= 0x78 && (right[128] >> 16) >= 0x78);
        const size_t lins = list_at(dls, "lins");
        // the instrument list last in the file (as some programs write it), so that "to the end" is its true end
        const uint32_t n = dls[lins + 4] | dls[lins + 5] << 8 | dls[lins + 6] << 16 | static_cast<uint32_t>(dls[lins + 7]) << 24;
        const Bytes part(dls.begin() + lins, dls.begin() + lins + 8 + n);
        Bytes moved(dls.begin(), dls.begin() + lins); moved.insert(moved.end(), dls.begin() + lins + 8 + n, dls.end());
        const size_t at = moved.size(); moved.insert(moved.end(), part.begin(), part.end());
        CHECK(places(moved) == right);
        const uint32_t lies[] = {n + 1000, 0x7FFFFFEFu, 0x7FFFFFF0u, 0x7FFFFFFFu};
        for (uint32_t lie : lies) { const std::vector<unsigned> p = places(with_length(moved, at, lie)); CHECK(p.empty() || p == right); }
        size_t last = 0; for (size_t i = at; (i = list_at(moved, "ins ", i)) != 0; ++i) last = i;
        for (uint32_t lie : lies) { const std::vector<unsigned> p = places(with_length(moved, last, lie)); CHECK(p.empty() || p == right); }
        CHECK(places(with_length(moved, at, 0xFFFFFFF0u)).empty());   // 2 GB and more: refused by the parser
        // an odd-sized chunk of another kind before the list, and one with a lie in it: nothing after it is read, nothing breaks
        Bytes odd = moved; const Bytes junk = one_chunk("junk", Bytes(7, 1)); odd.insert(odd.begin() + 12, junk.begin(), junk.end());
        CHECK(places(odd) == right);
        places(with_length(odd, 12, 0x7FFFFFFFu));
        // the lie on an unknown chunk between two instruments: what comes before it is loaded
        size_t mid = at; for (int i = 0; i < 65; ++i) mid = list_at(moved, "ins ", mid + 1);
        Bytes gap = moved; gap.insert(gap.begin() + mid, junk.begin(), junk.end());
        gap = with_length(gap, at, n + static_cast<uint32_t>(junk.size()));
        CHECK(places(gap) == right);
        for (uint32_t lie : lies) {
            const std::vector<unsigned> p = places(with_length(gap, mid, lie));
            std::printf("  unknown chunk of length %x: %u instruments, reads before the file so far: %d\n", lie, static_cast<unsigned>(p.size()), outside);
            for (size_t i = 0; i < p.size() && i < 64; ++i) if (p[i] != right[i]) { CHECK(!"an instrument before the chunk is in the wrong place"); break; }
        }
        CHECK(outside == 0);
        for (size_t cut = moved.size() - 40; cut < moved.size(); ++cut) places(Bytes(moved.begin(), moved.begin() + cut));   // cut-off files
    }
    std::printf("%d checks, %d failures\n%s\n", checks, failures, failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}

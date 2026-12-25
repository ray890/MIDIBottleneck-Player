// tests of the ZIP decoder. Usage: midibn-zip-tests [FIXTURE_DIR]  (FIXTURE_DIR from tests/make-zip-fixtures.py; without it only the in-test archives run)
#include "midibn/app/player_controller.h"
#include "midibn/format/display_format.h"
#include "midibn/midi_loader.h"
#include "midibn/null_output.h"
#include "midibn/zip_archive.h"
#include "midibn/platform.h"
#ifdef _WIN32
#include "win32_platform.h"
#include "win32_timing.h"
#else
#include "linux_platform.h"
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

// memory that runs out at a chosen moment: after g_allowed more blocks every further one is refused (-1: no limit).
static long g_allowed = -1;
void* operator new(size_t n)
{
    if (g_allowed == 0) throw std::bad_alloc();
    if (g_allowed > 0) --g_allowed;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }

using namespace midibn;
typedef std::vector<uint8_t> Bytes;

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

class MemSource : public platform::ByteSource {
public:
    explicit MemSource(const Bytes& b) : b_(b) {}
    int64_t size() const override { return static_cast<int64_t>(b_.size()); }
    size_t read_at(int64_t o, uint8_t* p, size_t n) override
    {
        if (o < 0 || o >= size()) return 0;
        n = std::min<size_t>(n, b_.size() - static_cast<size_t>(o));
        std::memcpy(p, b_.data() + o, n);
        return n;
    }
private:
    Bytes b_;
};

class MemScratch : public platform::ScratchFile {
public:
    int64_t size() const override { return static_cast<int64_t>(b.size()); }
    size_t read_at(int64_t o, uint8_t* p, size_t n) override
    {
        if (o < 0 || o >= size()) return 0;
        n = std::min<size_t>(n, b.size() - static_cast<size_t>(o));
        std::memcpy(p, b.data() + o, n);
        return n;
    }
    bool append(const uint8_t* d, size_t n, std::string&) override { b.insert(b.end(), d, d + n); return true; }
    Bytes b;
};
class FakeFiles : public platform::FileSystem {
public:
    int scratches = 0;
    std::unique_ptr<platform::ByteSource> open_read(const std::string&, std::string& e) override { e = "no"; return nullptr; }
    std::unique_ptr<platform::ScratchFile> create_scratch(std::string&) override { ++scratches; return std::unique_ptr<platform::ScratchFile>(new MemScratch()); }
};

static void put(Bytes& b, uint64_t v, int n) { for (int i = 0; i < n; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }

// ---- a small deflate encoder for the tests: stored blocks, or fixed Huffman codes with greedy matching
struct Bits {
    Bytes out; uint32_t acc = 0; int n = 0;
    void bits(uint32_t v, int c) { for (int i = 0; i < c; ++i) { acc |= ((v >> i) & 1u) << n; if (++n == 8) { out.push_back(static_cast<uint8_t>(acc)); acc = 0; n = 0; } } }
    void code(uint32_t v, int c) { for (int i = c - 1; i >= 0; --i) bits((v >> i) & 1u, 1); }   // Huffman codes go most significant bit first
    void flush() { if (n) { out.push_back(static_cast<uint8_t>(acc)); acc = 0; n = 0; } }
};
static const int kLB[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const int kLE[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const int kDB[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const int kDE[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static void fixed_symbol(Bits& w, int s) { if (s < 144) w.code(0x30 + s, 8); else if (s < 256) w.code(0x190 + s - 144, 9); else if (s < 280) w.code(s - 256, 7); else w.code(0xC0 + s - 280, 8); }
static Bytes deflate_fixed(const Bytes& d)
{
    Bits w; w.bits(1, 1); w.bits(1, 2);
    std::vector<int> head(1 << 15, -1);
    size_t i = 0;
    while (i < d.size()) {
        int best = 0, dist = 0;
        if (i + 3 <= d.size()) {
            const uint32_t h = (d[i] | (d[i + 1] << 8) | (d[i + 2] << 16)) * 2654435761u >> 17;
            const int c = head[h];
            head[h] = static_cast<int>(i);
            if (c >= 0 && i - static_cast<size_t>(c) <= 32768) { size_t l = 0; while (i + l < d.size() && l < 258 && d[static_cast<size_t>(c) + l] == d[i + l]) ++l; if (l >= 3) { best = static_cast<int>(l); dist = static_cast<int>(i) - c; } }
        }
        if (best < 3) { fixed_symbol(w, d[i++]); continue; }
        int ls = 28; while (kLB[ls] > best) --ls;
        fixed_symbol(w, 257 + ls); w.bits(static_cast<uint32_t>(best - kLB[ls]), kLE[ls]);
        int ds = 29; while (kDB[ds] > dist) --ds;
        w.code(static_cast<uint32_t>(ds), 5); w.bits(static_cast<uint32_t>(dist - kDB[ds]), kDE[ds]);
        i += static_cast<size_t>(best);
    }
    fixed_symbol(w, 256); w.flush();
    return w.out;
}
static Bytes deflate_stored(const Bytes& d)
{
    Bytes o; size_t i = 0;
    do { const size_t n = std::min<size_t>(d.size() - i, 40000); o.push_back(i + n >= d.size() ? 1 : 0); put(o, n, 2); put(o, n ^ 0xFFFF, 2); o.insert(o.end(), d.begin() + static_cast<long>(i), d.begin() + static_cast<long>(i + n)); i += n; } while (i < d.size());
    return o;
}

struct Member { std::string name; Bytes raw, payload; int method = 8; uint16_t flags = 0; bool crc_wrong = false; };
static Bytes build_zip(const std::vector<Member>& ms, bool zip64 = false, size_t prefix = 0)
{
    Bytes z(prefix, 0x55), cd;
    for (size_t k = 0; k < ms.size(); ++k) {
        const Member& m = ms[k];
        const uint32_t crc = zip::crc32_update(0, m.raw.data(), m.raw.size()) ^ (m.crc_wrong ? 1u : 0u);
        const uint64_t off = z.size() - prefix;
        put(z, 0x04034B50, 4); put(z, 45, 2); put(z, m.flags, 2); put(z, static_cast<uint64_t>(m.method), 2); put(z, 0, 4); put(z, crc, 4);
        put(z, zip64 ? 0xFFFFFFFFu : m.payload.size(), 4); put(z, zip64 ? 0xFFFFFFFFu : m.raw.size(), 4); put(z, m.name.size(), 2); put(z, zip64 ? 20 : 0, 2);
        z.insert(z.end(), m.name.begin(), m.name.end());
        if (zip64) { put(z, 1, 2); put(z, 16, 2); put(z, m.raw.size(), 8); put(z, m.payload.size(), 8); }
        z.insert(z.end(), m.payload.begin(), m.payload.end());
        put(cd, 0x02014B50, 4); put(cd, 45, 2); put(cd, 45, 2); put(cd, m.flags, 2); put(cd, static_cast<uint64_t>(m.method), 2); put(cd, 0, 4); put(cd, crc, 4);
        put(cd, zip64 ? 0xFFFFFFFFu : m.payload.size(), 4); put(cd, zip64 ? 0xFFFFFFFFu : m.raw.size(), 4); put(cd, m.name.size(), 2); put(cd, zip64 ? 28 : 0, 2);
        put(cd, 0, 2); put(cd, 0, 2); put(cd, 0, 2); put(cd, 0, 4); put(cd, zip64 ? 0xFFFFFFFFu : off, 4);
        cd.insert(cd.end(), m.name.begin(), m.name.end());
        if (zip64) { put(cd, 1, 2); put(cd, 24, 2); put(cd, m.raw.size(), 8); put(cd, m.payload.size(), 8); put(cd, off, 8); }
    }
    const uint64_t cd_off = z.size() - prefix;
    z.insert(z.end(), cd.begin(), cd.end());
    if (zip64) {
        const uint64_t rec = z.size() - prefix;
        put(z, 0x06064B50, 4); put(z, 44, 8); put(z, 45, 2); put(z, 45, 2); put(z, 0, 4); put(z, 0, 4); put(z, ms.size(), 8); put(z, ms.size(), 8); put(z, cd.size(), 8); put(z, cd_off, 8);
        put(z, 0x07064B50, 4); put(z, 0, 4); put(z, rec, 8); put(z, 1, 4);
    }
    put(z, 0x06054B50, 4); put(z, 0, 2); put(z, 0, 2);
    put(z, zip64 ? 0xFFFF : ms.size(), 2); put(z, zip64 ? 0xFFFF : ms.size(), 2); put(z, zip64 ? 0xFFFFFFFFu : cd.size(), 4); put(z, zip64 ? 0xFFFFFFFFu : cd_off, 4); put(z, 0, 2);
    return z;
}
static Member stored(const std::string& n, const Bytes& d) { Member m; m.name = n; m.raw = d; m.payload = d; m.method = 0; return m; }
static Member fixed(const std::string& n, const Bytes& d) { Member m; m.name = n; m.raw = d; m.payload = deflate_fixed(d); return m; }
static Bytes sample(size_t n, uint32_t seed)
{
    Bytes d; uint32_t s = seed;
    while (d.size() < n) { s = s * 1664525u + 1013904223u; if ((s >> 28) < 6 && d.size() > 40) { const size_t from = (s >> 8) % (d.size() - 20), len = 3 + (s >> 3) % 40; for (size_t i = 0; i < len && d.size() < n; ++i) d.push_back(d[from + i]); } else d.push_back(static_cast<uint8_t>(s >> 20)); }
    for (size_t i = 100; i < 200 && i < n; ++i) d[i] = 7;   // a run (distance 1 overlaps)
    return d;
}
static bool same(platform::ByteSource& s, const Bytes& want)
{
    if (s.size() != static_cast<int64_t>(want.size())) return false;
    Bytes got(want.size());
    size_t at = 0;
    while (at < got.size()) { const size_t r = s.read_at(static_cast<int64_t>(at), got.data() + at, std::min<size_t>(got.size() - at, 1 << 20)); if (!r) return false; at += r; }
    return got == want;
}
static zip::OpenResult open(const Bytes& z, platform::FileSystem* f = nullptr, int64_t limit = 0) { zip::OpenOptions o; o.memory_limit = limit; return zip::open_midi_member(std::unique_ptr<platform::ByteSource>(new MemSource(z)), f, o); }
static bool has(const std::string& s, const char* t) { return s.find(t) != std::string::npos; }

static void in_test_archives()
{
    const std::string crcText = "123456789";
    CHECK(zip::crc32_update(0, reinterpret_cast<const uint8_t*>(crcText.data()), 9) == 0xCBF43926u);
    const Bytes data = sample(300000, 1);
    uint32_t bytewise = 0; for (size_t i = 0; i < 1000; ++i) bytewise = zip::crc32_update(bytewise, &data[i], 1);
    CHECK(bytewise == zip::crc32_update(0, data.data(), 1000));
    { Bytes junk(100, 'x'); MemSource s(junk); CHECK(!zip::looks_like_zip(s)); Bytes mthd = { 'M', 'T', 'h', 'd' }; mthd.resize(40); MemSource m(mthd); CHECK(!zip::looks_like_zip(m)); }
    { zip::OpenResult r = open(build_zip({ stored("a.mid", data) })); CHECK(r.source && same(*r.source, data) && r.member == "a.mid"); }
    { zip::OpenResult r = open(build_zip({ fixed("song.mid", data) })); CHECK(r.source && same(*r.source, data)); }   // fixed Huffman, back references, overlapping runs
    { Member m = fixed("x.mid", data); m.payload = deflate_stored(data); zip::OpenResult r = open(build_zip({ m })); CHECK(r.source && same(*r.source, data)); }   // stored blocks inside deflate
    { zip::OpenResult r = open(build_zip({ fixed("a.mid", data) }, true)); CHECK(r.source && same(*r.source, data)); }   // ZIP64
    { zip::OpenResult r = open(build_zip({ stored("a.mid", data) }, true)); CHECK(r.source && same(*r.source, data)); }
    { zip::OpenResult r = open(build_zip({ fixed("a.mid", data) }, false, 123)); CHECK(r.source && same(*r.source, data)); }   // data in front (a self-extractor)
    { FakeFiles f; zip::OpenResult r = open(build_zip({ fixed("a.mid", data) }), &f, 1000); CHECK(r.source && r.used_scratch && f.scratches == 1 && same(*r.source, data)); }   // a temporary file
    { FakeFiles f; zip::OpenResult r = open(build_zip({ fixed("a.mid", data) }), &f); CHECK(r.source && !r.used_scratch && f.scratches == 0); }
    { zip::OpenResult r = open(build_zip({ fixed("zz.txt", data), fixed("B/two.MID", sample(5000, 2)), fixed("a/one.mid", data), fixed("__MACOSX/a/._one.mid", data), fixed("dir/", Bytes(1, 0)), fixed("c.kar", data) }));
      CHECK(r.source && r.midi_entries == 3 && r.member == "a/one.mid" && same(*r.source, data)); }   // several: the largest; a tie (a/one.mid, c.kar) goes to the first in the archive
    { const Bytes s1 = sample(1000, 4), s2 = sample(20000, 5), s3 = sample(90000, 6);
      zip::OpenResult r = open(build_zip({ stored("a.mid", s1), stored("b.mid", s2), stored("c.mid", s3) }));
      CHECK(r.source && r.member == "c.mid" && r.midi_entries == 3 && same(*r.source, s3));   // the largest is the last
      r = open(build_zip({ fixed("one.mid", s1), fixed("two.mid", s3), fixed("three.mid", s2) }));
      CHECK(r.source && r.member == "two.mid" && same(*r.source, s3));   // the largest is in the middle; deflated
      r = open(build_zip({ fixed("a.mid", s1), fixed("deep/er/z.MIDI", s3), fixed("b.rmi", s2) }));
      CHECK(r.source && r.member == "deep/er/z.MIDI" && same(*r.source, s3));   // inside folders
      r = open(build_zip({ stored("first.mid", s2), fixed("second.kar", s2), stored("third.mid", s1) }));
      CHECK(r.source && r.member == "first.mid" && same(*r.source, s2));   // a tie: the first in the archive
      r = open(build_zip({ stored("zzz.mid", s2), stored("aaa.mid", s2) }));
      CHECK(r.source && r.member == "zzz.mid");   // a tie is by archive order, not by name
      r = open(build_zip({ stored("notes.txt", s3), stored("pic.png", s3), stored("__MACOSX/big.mid", s3), stored("small.mid", s1), stored("dir/", Bytes(1, 0)) }));
      CHECK(r.source && r.member == "small.mid" && r.midi_entries == 1 && same(*r.source, s1)); }   // larger non-MIDI entries are ignored
    // the list of MIDI files and opening a chosen one
    { const Bytes s1 = sample(1000, 4), s2 = sample(20000, 5), s3 = sample(90000, 6);
      const Bytes z = build_zip({ stored("notes.txt", s3), fixed("one.mid", s1), stored("__MACOSX/._two.mid", s3), fixed("dir/two.MID", s3), stored("three.kar", s2), stored("dir/", Bytes(1, 0)) });
      MemSource src(z); std::vector<zip::MidiMember> list; std::string err;
      CHECK(zip::list_midi_members(src, list, err) && list.size() == 3 && list[0].name == "one.mid" && list[1].name == "dir/two.MID" && list[2].name == "three.kar");   // archive order, MIDI files only
      CHECK(list.size() == 3 && list[0].size == s1.size() && list[1].size == s3.size() && list[2].size == s2.size());
      CHECK(zip::default_member_index(list) == 1 && zip::default_member_index(std::vector<zip::MidiMember>()) == -1);
      zip::OpenResult r = open(z);
      CHECK(r.source && r.member == "dir/two.MID" && r.member_index == 1 && r.midi_members.size() == 3 && r.midi_members[2].name == "three.kar");   // the default stays the largest
      auto pick = [&z](const char* name, platform::FileSystem* f, int64_t limit) { zip::OpenOptions o; o.member = name; o.memory_limit = limit; return zip::open_midi_member(std::unique_ptr<platform::ByteSource>(new MemSource(z)), f, o); };
      r = pick("one.mid", nullptr, 0); CHECK(r.source && r.member == "one.mid" && r.member_index == 0 && same(*r.source, s1));   // deflated, to memory
      r = pick("three.kar", nullptr, 0); CHECK(r.source && r.member == "three.kar" && r.member_index == 2 && same(*r.source, s2));   // stored, read in place
      { FakeFiles f; r = pick("dir/two.MID", &f, 1000); CHECK(r.source && r.used_scratch && f.scratches == 1 && same(*r.source, s3)); }   // above the memory limit (as a 32-bit program's 64 MB): a temporary file
      r = pick("gone.mid", nullptr, 0); CHECK(!r.source && has(r.error, "no longer contains") && has(r.error, "gone.mid") && r.midi_members.size() == 3);
      // two files of one name: the index tells them apart; an index that no longer fits falls back to the name
      { const Bytes twice = build_zip({ fixed("same.mid", s1), stored("same.mid", s2), fixed("other.mid", s3) });
        auto at = [&twice](const char* name, int index) { zip::OpenOptions o; o.member = name; o.member_index = index; return zip::open_midi_member(std::unique_ptr<platform::ByteSource>(new MemSource(twice)), nullptr, o); };
        r = at("same.mid", 1); CHECK(r.source && r.member_index == 1 && same(*r.source, s2));
        r = at("same.mid", 0); CHECK(r.source && r.member_index == 0 && same(*r.source, s1));
        r = at("same.mid", -1); CHECK(r.source && r.member_index == 0 && same(*r.source, s1));
        r = at("same.mid", 2); CHECK(r.source && r.member_index == 0 && same(*r.source, s1));
        r = at("other.mid", 99); CHECK(r.source && r.member_index == 2 && same(*r.source, s3)); }
      r = pick("notes.txt", nullptr, 0); CHECK(!r.source && has(r.error, "no longer contains"));   // only a MIDI file can be chosen
      Bytes cut(z.begin(), z.begin() + static_cast<long>(z.size() - 10)); MemSource bad(cut);
      CHECK(!zip::list_midi_members(bad, list, err) && list.empty() && !err.empty()); }
    { Member m = fixed("a.mid", data); m.crc_wrong = true; CHECK(has(open(build_zip({ m })).error, "checksum")); m.method = 0; m.payload = data; CHECK(has(open(build_zip({ m })).error, "checksum")); }
    { Bytes z = build_zip({ stored("a.mid", data) }); z[40 + 5 + 100] ^= 0x10; zip::OpenResult r = open(z); CHECK(!r.source && has(r.error, "checksum")); }
    { Member m = fixed("a.mid", data); m.flags = 1; CHECK(has(open(build_zip({ m })).error, "password")); m.flags = 0; m.method = 99; CHECK(has(open(build_zip({ m })).error, "password")); m.method = 12; CHECK(has(open(build_zip({ m })).error, "compression method 12")); }
    CHECK(has(open(build_zip({ stored("readme.txt", data) })).error, "does not contain a MIDI"));
    { Bytes z = build_zip({ fixed("a.mid", data) }); int ok = 0, bad = 0; for (size_t n = 0; n < z.size(); n += (n < 200 || n + 200 > z.size()) ? 1 : 997) { Bytes cut(z.begin(), z.begin() + static_cast<long>(n)); zip::OpenResult r = open(cut); if (r.source) ++ok; else { ++bad; CHECK(!r.error.empty()); } }
      CHECK(ok == 0 && bad > 100); }   // every truncation is refused with a message
    { Bytes z = build_zip({ fixed("a.mid", data) }); uint32_t s = 7; int refused = 0; for (int t = 0; t < 400; ++t) { Bytes c = z; s = s * 1664525u + 1013904223u; c[(s >> 8) % (c.size() - 100) + 30] ^= static_cast<uint8_t>(1 + (s >> 24) % 255); zip::OpenResult r = open(c); if (!r.source) ++refused; }
      CHECK(refused >= 395); }   // damaged data never crashes and is (all but never) accepted: the CRC catches the rest
    {   // blocks that unpack to nothing (3 MB of them): Cancel is still asked about while they are read
        Bits w; for (int i = 0; i < 2500000; ++i) { w.bits(0, 1); w.bits(1, 2); w.code(0, 7); }
        Member m = fixed("a.mid", data); m.payload = w.out;
        struct Late : LoadMonitor { int asked = 0; void progress(const LoadProgress&) override {} bool cancellation_requested() override { return ++asked > 2; } } late;
        zip::OpenOptions o; o.monitor = &late;
        zip::OpenResult r = zip::open_midi_member(std::unique_ptr<platform::ByteSource>(new MemSource(build_zip({ m }))), nullptr, o); CHECK(!r.source && r.cancelled); }
    { struct Cancel : LoadMonitor { void progress(const LoadProgress&) override {} bool cancellation_requested() override { return true; } } c; zip::OpenOptions o; o.monitor = &c;
      zip::OpenResult r = zip::open_midi_member(std::unique_ptr<platform::ByteSource>(new MemSource(build_zip({ fixed("a.mid", data) }))), nullptr, o); CHECK(!r.source && r.cancelled); }
}

static double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#ifdef _WIN32
typedef win32::Win32FileSystem RealFiles;
#else
typedef posix::PosixFileSystem RealFiles;
#endif
// P21-9XREL3: reads through the player's own file layer, not std::ifstream, whose libstdc++ file code imports msvcrt
// _fstat64 (absent on Windows 98 SE), _lseeki64, _read, _fileno and _fdopen (not proven on Windows 95) and _wfopen (denied on 9x).
static Bytes read_file(const std::string& p)
{
    RealFiles files; std::string err; Bytes b;
    std::unique_ptr<platform::ByteSource> f = files.open_read(p, err);
    if (!f || f->size() <= 0) return b;
    b.resize(static_cast<size_t>(f->size()));
    size_t got = 0;
    while (got < b.size()) { const size_t n = f->read_at(static_cast<int64_t>(got), b.data() + got, b.size() - got); if (n == 0) break; got += n; }
    b.resize(got);
    return b;
}
static bool load_summary(platform::ByteSource& s, int64_t& events, int64_t& us, int& tracks, int64_t& notes)
{
    Song song; LoadError e; LoadOptions o;
    if (!load_song(s, o, song, e)) { std::printf("load error %s\n", e.message.c_str()); return false; }
    events = song.store.count(); us = song.duration_us; tracks = song.track_count; notes = song.note_count; return true;
}

static void fixtures(const std::string& dir)
{
    RealFiles files; std::string err;
    const char* names[] = { "small-dynamic.zip", "small-stored.zip", "small-zip64.zip", "small-zip64-stored.zip" };
    const Bytes small = read_file(dir + "/small.mid");
    CHECK(!small.empty());
    if (small.empty()) { std::printf("ERROR: no archives from make-zip-fixtures.py in %s\n", dir.c_str()); return; }
    for (const char* n : names) { zip::OpenOptions o; std::unique_ptr<platform::ByteSource> f = files.open_read(dir + "/" + n, err); zip::OpenResult r = zip::open_midi_member(std::move(f), &files, o); CHECK(r.source && same(*r.source, small)); if (!r.source) std::printf("  %s: %s\n", n, r.error.c_str()); }
    { zip::OpenOptions o; zip::OpenResult r = zip::open_midi_member(files.open_read(dir + "/several.zip", err), &files, o); CHECK(r.source && r.member == "b/second.MID" && r.midi_entries == 3 && r.source->size() == static_cast<int64_t>(small.size()) && !same(*r.source, small)); }   // three MIDI files of one size: the first in the archive
    {   // every MIDI file of several.zip can be chosen (b/second.MID and c.kar hold the same song; a/first.mid is small.mid)
        std::vector<zip::MidiMember> list; std::unique_ptr<platform::ByteSource> f = files.open_read(dir + "/several.zip", err);
        CHECK(f && zip::list_midi_members(*f, list, err) && list.size() == 3 && list[0].name == "b/second.MID");
        std::vector<Bytes> got;
        for (size_t i = 0; i < list.size(); ++i) {
            zip::OpenOptions o; o.member = list[i].name;
            zip::OpenResult r = zip::open_midi_member(files.open_read(dir + "/several.zip", err), &files, o);
            CHECK(r.source && r.member == list[i].name && r.member_index == static_cast<int>(i));
            if (r.source) { Bytes b(static_cast<size_t>(r.source->size())); r.source->read_at(0, b.data(), b.size()); got.push_back(b); }
        }
        CHECK(got.size() == 3 && list[1].name == "a/first.mid" && list[2].name == "c.kar" && got[1] == small && got[0] == got[2] && got[0] != got[1]);
    }
    const Bytes big = read_file(dir + "/big.mid");
    CHECK(!big.empty());
    for (int mode = 0; mode < 3; ++mode) {   // 0: deflate to memory, 1: deflate to a temporary file, 2: stored in place
        zip::OpenOptions o; o.memory_limit = mode == 1 ? 1000 : 0;
        const double t0 = now_ms();
        zip::OpenResult r = zip::open_midi_member(files.open_read(dir + (mode == 2 ? "/big-stored.zip" : "/big.zip"), err), &files, o);
        const double t1 = now_ms();
#if defined(MIDIBN_WIN98_BUILD)
        const bool wantScratch = false;   // P21-9XREL: the 9x player has no temporary file (win98_platform.cpp create_scratch): always memory
#else
        const bool wantScratch = mode == 1 || (mode == 0 && sizeof(void*) < 8 && static_cast<int64_t>(big.size()) > (64ll << 20));   // a 32-bit program unpacks above 64 MB to a temporary file by itself
#endif
        CHECK(r.source && same(*r.source, big) && r.used_scratch == wantScratch);
        if (r.source) std::printf("  big %s: unpack %.0f ms\n", mode == 0 ? "deflate/memory" : mode == 1 ? "deflate/temp file" : "stored", t1 - t0);
    }
    int64_t e1 = 0, u1 = 0, n1 = 0, e2 = 0, u2 = 0, n2 = 0; int t1c = 0, t2c = 0;
    const double a0 = now_ms();
    std::unique_ptr<platform::ByteSource> plain = files.open_read(dir + "/big.mid", err);
    const bool okPlain = load_summary(*plain, e1, u1, t1c, n1);
    const double a1 = now_ms();
    zip::OpenOptions o;
    zip::OpenResult r = zip::open_midi_member(files.open_read(dir + "/big.zip", err), &files, o);
    const double b1 = now_ms();
    const bool okZip = r.source && load_summary(*r.source, e2, u2, t2c, n2);
    const double b2 = now_ms();
    CHECK(okPlain && okZip && e1 == e2 && u1 == u2 && t1c == t2c && n1 == n2 && e1 > 0);
    std::printf("  open times: plain .mid load %.0f ms; zipped: unpack %.0f ms + load %.0f ms = %.0f ms (events %lld, tracks %d)\n", a1 - a0, b1 - a1 - 0.0 + 0.0 * (b1 - a1), b2 - b1, (b1 - a1) + (b2 - b1), static_cast<long long>(e1), t1c);
}

// ---- too little memory
static Bytes chars(const char* p, size_t n) { return Bytes(p, p + n); }
static Bytes song_file(int format, const std::vector<Bytes>& tracks)
{
    Bytes b = chars("MThd\0\0\0\6\0", 9);
    b.push_back(static_cast<uint8_t>(format)); b.push_back(0); b.push_back(static_cast<uint8_t>(tracks.size())); b.push_back(1); b.push_back(0xE0);
    for (const Bytes& t : tracks) {
        const Bytes head = chars("MTrk\0\0", 6);
        b.insert(b.end(), head.begin(), head.end());
        b.push_back(static_cast<uint8_t>(t.size() >> 8)); b.push_back(static_cast<uint8_t>(t.size()));
        b.insert(b.end(), t.begin(), t.end());
    }
    return b;
}
// Runs `body` with memory for 0, 1, 2 ... blocks until it has enough; the body makes a Little just before the call it tests. body: false when it refused without a text. No refusal may leave
// as an error of its own: the players have nothing around the loading thread that would catch it, so the program would end.
static const char* g_what = "";
static long g_moment = 0;
static bool g_enough = false;
struct Little { Little() { g_allowed = g_moment; } ~Little() { g_enough = g_allowed > 0; g_allowed = -1; } };
static void ended() { g_allowed = -1; std::printf("FAIL %s: with memory for %ld blocks the program was ended\n", g_what, g_moment); std::fflush(stdout); std::_Exit(1); }
static void with_little_memory(const char* what, const std::function<bool()>& body)
{
    g_what = what;
    std::set_terminate(ended);
    long n = 0, escaped = 0, silent = 0;
    for (; n < 5000; ++n) {
        bool said = true;
        g_moment = n;
        g_enough = false;
        try { said = body(); } catch (const std::bad_alloc&) { ++escaped; }
        if (!said) ++silent;
        if (g_enough) break;
    }
    if (escaped || silent) std::printf("%s: of %ld moments, %ld ended in an error nobody catches, %ld gave no text\n", what, n, escaped, silent);
    CHECK(escaped == 0);
    CHECK(silent == 0);
    CHECK(n > 3 && n < 5000);
}
static void little_memory()
{
    const Bytes notes = chars("\0\xFF\3\5Piano\0\xFF\x51\3\7\xA1\x20\0\x90\x3C\x64\x60\x80\x3C\0\0\xF0\5\1\2\3\4\xF7\0\xFF\x2F\0", 36);
    Bytes cut = song_file(1, { notes, notes });
    cut.resize(cut.size() - 9);
    struct Case { const char* name; Bytes data; } cases[] = { { "one song", song_file(1, { notes, notes }) }, { "two songs (format 2)", song_file(2, { notes, notes }) }, { "a cut file", cut } };
    for (const Case& c : cases) {
        MemSource source(c.data);
        with_little_memory((std::string("load, ") + c.name).c_str(), [&] { Song s; LoadError e; bool ok; { Little l; ok = load_song(source, LoadOptions(), s, e); } return ok || !e.message.empty(); });
        with_little_memory((std::string("inspect, ") + c.name).c_str(), [&] { PreflightCounts n; LoadError e; bool ok; { Little l; ok = preflight_scan(source, n, e); } return ok || !e.message.empty(); });
        for (int how = 0; how < 4; ++how) {              // as the players load; from how 2 on as the 32-bit ones, which load a first part
            LoadFlowOptions o;
            o.force_preflight = how != 0;
            o.partial_load = how >= 2;
            if (how == 3) o.free_memory = [] { return int64_t(1); };
            const auto load = [&] { Song s; LoadError e; LoadFlowResult r; { Little l; r = load_with_preflight(source, 4, o, s, e); } return r == LoadFlowResult::Loaded || !e.message.empty(); };
            with_little_memory((std::string("the players' load ") + std::to_string(how) + ", " + c.name).c_str(), load);
        }
    }
    const Bytes z = build_zip({ fixed("a rather long name for a song.mid", cases[0].data), stored("b.mid", cases[0].data) });
    with_little_memory("open a ZIP file", [&] { std::unique_ptr<platform::ByteSource> s(new MemSource(z)); zip::OpenResult r; { Little l; r = zip::open_midi_member(std::move(s), nullptr, zip::OpenOptions()); } return r.source || !r.error.empty(); });
    MemSource list(z);
    with_little_memory("list a ZIP file", [&] { std::vector<zip::MidiMember> m; std::string e; bool ok; { Little l; ok = zip::list_midi_members(list, m, e); } return ok || !e.empty(); });
}
static void moved_without_memory()
{
    // Moving a song's tempo list takes one block. Without memory for it: an error that can be caught, and nothing has changed.
    TempoTimes from(std::vector<TempoRecord>{ TempoRecord{ 0, 500000, 0, 0 } }, 480), to(std::vector<TempoRecord>{ TempoRecord{ 0, 250000, 0, 0 } }, 480);
    int refused = 0;
    g_allowed = 0;
    try { TempoTimes made(std::move(from)); } catch (const std::bad_alloc&) { ++refused; }
    try { to = std::move(from); } catch (const std::bad_alloc&) { ++refused; }
    g_allowed = -1;
    CHECK(refused == 2);
    CHECK(from.micros_at(480) == 500000 && to.micros_at(480) == 250000);
}

// ---- what a copy that lost bytes leaves of a song, and how much of it is read again
static Bytes without_returns(const Bytes& b) { Bytes out; for (uint8_t v : b) if (v != 0x0D) out.push_back(v); return out; }
struct Read { bool ok; int64_t notes, duration; std::string text, error; };
static Read read_damaged(const Bytes& b)
{
    MemSource source(b);
    Song s; LoadError e; LoadFlowOptions o; o.force_preflight = true;
    const LoadFlowResult r = load_with_preflight(source, 4, o, s, e);
    Song plain; LoadError pe;
    const bool ok = load_song(source, LoadOptions(), plain, pe);
    CHECK(ok == (r == LoadFlowResult::Loaded) && (!ok || plain.note_count == s.note_count));   // both ways of reading agree
    return Read{ ok, ok ? plain.note_count : 0, ok ? plain.duration_us : 0, format::format_load_repairs(plain.repairs), pe.message };
}
static void damaged_structure()
{
    const auto notes = [](int count, uint8_t key) { Bytes t; for (int i = 0; i < count; ++i) { const uint8_t n[8] = { 0x10, 0x90, key, 0x40, 0x10, 0x80, key, 0 }; t.insert(t.end(), n, n + 8); } const uint8_t end[4] = { 0, 0xFF, 0x2F, 0 }; t.insert(t.end(), end, end + 4); return t; };
    // 13 tracks: the 0D of the header's count is lost. 417 notes make a track of 3,340 bytes (0D 0C): the 0D of its length is lost.
    std::vector<Bytes> thirteen(13, notes(2, 60));
    thirteen[4] = notes(417, 61);
    const Bytes whole = song_file(1, thirteen), lost = without_returns(whole);
    CHECK(whole.size() == lost.size() + 2);
    const Read sound = read_damaged(whole), again = read_damaged(lost);
    CHECK(sound.ok && sound.notes == 24 + 417 && sound.text.empty());
    CHECK(again.ok && again.notes == sound.notes && again.duration == sound.duration);
    CHECK(again.text == "Loaded with repairs: 2 lost bytes put back");
    // One 0D anywhere shows that this is not such a copy.
    Bytes one = lost; one[one.size() - 6] = 0x0D;
    CHECK(!read_damaged(one).ok);
    // Twelve tracks where thirteen are named after the repair: nothing fits, so it is refused.
    Bytes fewer = without_returns(song_file(1, std::vector<Bytes>(12, notes(2, 60)))); fewer.erase(fewer.begin() + 11);
    CHECK(!read_damaged(fewer).ok);
    // The format number's first byte wrong, everything else right.
    Bytes wrong = song_file(1, { notes(3, 60), notes(4, 61) }); wrong[8] = 0x6D;
    const Read named = read_damaged(wrong);
    CHECK(named.ok && named.notes == 7 && named.text == "Loaded with repairs: damaged file header corrected");
    Bytes count = wrong; count[11] = 3;
    CHECK(!read_damaged(count).ok);
    // A byte lost inside the second track's events: the other tracks are whole, that one is kept up to the damage.
    Bytes middle = notes(20, 61);
    middle[8 * 5 + 1] = 0x0D; middle.erase(middle.begin() + 8 * 5 + 1);   // the status byte of the sixth note
    Bytes meta = middle; meta.insert(meta.begin(), { 0, 0xFF, 3, 1, 'x' });
    Bytes hole = song_file(1, { notes(6, 60), meta, notes(7, 62) });
    const size_t length = 14 + 8 + notes(6, 60).size() + 4;
    hole[length + 3] = static_cast<uint8_t>(hole[length + 3] + 1);         // the stated length still counts the lost byte
    const Read cut = read_damaged(hole);
    CHECK(cut.ok && cut.notes >= 6 + 7 + 5 && cut.notes < 6 + 7 + 20);
    // An event that claims to run past the end of the file: its track is cut there, the track after it stays.
    for (const uint8_t kind : { uint8_t(3), uint8_t(0x7F) }) {              // a name, another text
        Bytes longer = notes(5, 60); const uint8_t claim[8] = { 0, 0xFF, kind, 0xD0, 0xB2, 0x48, 'a', 'b' };   // not "far": Windows' headers define that word away
        longer.insert(longer.begin() + 8 * 3, claim, claim + 8);
        const Read kept = read_damaged(song_file(1, { longer, notes(7, 61) }));
        CHECK(kept.ok && kept.notes == 3 + 7 && kept.text == "Loaded with repairs: 1 track cut at damaged data");
    }
    // The only track, damaged at its start, with a length that is too long: refused, not opened with next to nothing in it.
    Bytes only = notes(30, 60); const uint8_t stray[2] = { 0, 0x11 }; only.insert(only.begin(), stray, stray + 2);   // data without a status
    Bytes alone = song_file(1, { only }); alone[21] = static_cast<uint8_t>(alone[21] + 9);
    const Read refused = read_damaged(alone);
    CHECK(!refused.ok && !refused.error.empty());
    std::printf("a byte lost inside a track: %lld of 33 notes, %s\n", (long long)cut.notes, cut.text.c_str());
}
#ifdef _WIN32
// The player's loading thread runs out of memory before the loader starts: a message, never the end of the program.
class NoMemoryFiles : public platform::FileSystem {
public:
    std::unique_ptr<platform::ByteSource> open_read(const std::string&, std::string&) override { throw std::bad_alloc(); }
    std::unique_ptr<platform::ScratchFile> create_scratch(std::string&) override { return nullptr; }
};
static void loading_thread_without_memory()
{
    std::set_terminate([] { std::printf("FAIL the loading thread without memory ended the program\n"); std::fflush(stdout); std::_Exit(1); });
    NoMemoryFiles files;
    app::PlayerEnvironment env;
    env.services = std::make_shared<win32::Win32EngineServices>();
    env.files = &files;
    env.list_devices = [] { return std::vector<platform::OutputDeviceInfo>(); };
    const auto out = [] { return std::shared_ptr<platform::MidiOutput>(std::make_shared<platform::RecordingMidiOutput>()); };
    env.create_winmm = env.create_kdmapi = env.create_winmm_direct = out;
    env.pointer_size = static_cast<int>(sizeof(void*));
    env.wake_ui = [] {};
    app::PlayerController player(env);
    player.open_file("song.mid");
    for (int i = 0; i < 2000 && player.loading(); ++i) { player.pump(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    CHECK(!player.loading() && !player.has_song());
    std::string said;
    for (const app::UiMessage& m : player.take_messages()) said += m.text;
    CHECK(said.find("memory") != std::string::npos);
}
#endif

int main(int argc, char** argv)
{
    in_test_archives();
    little_memory();
    moved_without_memory();
    damaged_structure();
#ifdef _WIN32
    loading_thread_without_memory();
#endif
    if (argc > 1) fixtures(argv[1]); else std::printf("(no fixture directory: the Python-made archives were not run)\n");
    std::printf("zip tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

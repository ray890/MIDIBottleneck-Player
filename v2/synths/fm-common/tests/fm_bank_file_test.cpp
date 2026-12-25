// fm_bank_file_test.cpp: midibn-fm-bank-file-test <DMXOPL's OP2 file (tests/data/dmxopl.op2)> [more bank files]
// More files are read after the checks; what was found in each is printed, and one that is refused fails the test.
// Small banks of every format, made here from the built-in Apogee set's sounds, read back; DMXOPL from its file against the built-in one, records and
// sound; damaged files, each placed against a page that cannot be read; a bank changed while the output plays. No sound device.
// Exit 0 = passed, 1 = a check failed, 2 = could not run.
#include "fm_core.h"
#include "fmsynth.h"
#include <cstdio>
#include <cstring>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
extern "C" {
extern const uint8_t g_hyb_dmx_data[]; extern const uint16_t g_hyb_dmx_prog[128], g_hyb_dmx_drum[47];
int32_t preset_factory_decode(uint8_t* out, uint32_t cap); int fm_dx7_test_part(unsigned part, const uint8_t* voice);
extern const uint8_t g_hyb_apg_data[]; extern const uint16_t g_hyb_apg_prog[128];
}
using namespace midibn;
typedef std::vector<uint8_t> B;
static int g_bad = 0, g_ok = 0;
static void check(bool ok, const std::string& what) { if (ok) ++g_ok; else { ++g_bad; std::printf("FAIL %s\n", what.c_str()); } }

// memory that ends exactly where an unreadable page begins: a read past the end stops the program (exit is then neither 0 nor 1)
struct Guard {
    uint8_t* base; size_t size;
    explicit Guard(size_t pages) : size(pages * 4096) {
#ifdef _WIN32
        base = static_cast<uint8_t*>(VirtualAlloc(nullptr, size + 65536, MEM_RESERVE, PAGE_NOACCESS));
        if (!base || !VirtualAlloc(base, size, MEM_COMMIT, PAGE_READWRITE)) { std::printf("ERROR: no guarded memory\n"); std::exit(2); }
#else
        base = static_cast<uint8_t*>(mmap(nullptr, size + 65536, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        if (base == MAP_FAILED || mprotect(base, size, PROT_READ | PROT_WRITE) != 0) { std::printf("ERROR: no guarded memory\n"); std::exit(2); }
#endif
    }
    const uint8_t* put(const uint8_t* d, size_t n) { uint8_t* p = base + size - n; std::memcpy(p, d, n); return p; }
};
static Guard g_guard(64);

static bool rd(const B& b, const char* name, FmBankFile& f, std::string& e) { return fm_bank_file_read(g_guard.put(b.data(), b.size()), b.size(), name, f, e); }
static void put16(B& b, size_t at, unsigned v) { b[at] = static_cast<uint8_t>(v); b[at + 1] = static_cast<uint8_t>(v >> 8); }

// a record's operator back to the chip's registers
static void regs(const uint8_t* o, uint8_t* r /* 20 40 60 80 E0 */)
{
    r[0] = static_cast<uint8_t>(((o[0] & 0x40) << 1) | ((o[0] & 0x80) >> 1) | ((o[1] & 1) << 5) | ((o[1] & 2) << 3) | o[9]);
    r[1] = static_cast<uint8_t>(o[7] | o[8]); r[2] = o[4]; r[3] = static_cast<uint8_t>((o[5] << 4) | (o[6] >> 4)); r[4] = o[0] & 7;
}
static const uint8_t* apg(int i) { return g_hyb_apg_data + g_hyb_apg_prog[i]; }
static unsigned c0(const uint8_t* r) { return (r[4] << 1) | (r[3] == 0 ? 1u : 0u); }
static void eleven(const uint8_t* r, uint8_t* p)
{
    uint8_t m[5], c[5]; regs(r + 16, m); regs(r + 26, c);
    for (int k = 0; k < 5; ++k) { p[2 * k] = m[k]; p[2 * k + 1] = c[k]; }
    p[10] = static_cast<uint8_t>(c0(r));
}
// the record read from a file must be the built-in one, apart from the loudness balance and (where the format has none) the note offset
static bool same(const FmBankFile& f, bool drum, int at, const uint8_t* want, int trim, bool offset)
{
    if (!(drum ? f.tables.has_drum : f.tables.has_prog)[at]) return false;
    uint8_t w[36]; std::memcpy(w, want, 36);
    w[15] = static_cast<uint8_t>(trim); if (!offset) w[8] = w[9] = 0;
    return std::memcmp((drum ? f.tables.drum : f.tables.prog)[at], w, 36) == 0;
}

static B wopl(int ver, int mel, int perc)
{
    const size_t one = ver >= 3 ? 66 : 62;
    B b(19 + (ver >= 2 ? 34 * (mel + perc) : 0));
    std::memcpy(&b[0], "WOPL3-BANK\0", 11); b[11] = static_cast<uint8_t>(ver); b[14] = static_cast<uint8_t>(mel); b[16] = static_cast<uint8_t>(perc);
    for (int k = 0; k < mel + perc; ++k) for (int i = 0; i < 128; ++i) {
        B s(one); const uint8_t* r = apg(i); uint8_t m[5], c[5]; regs(r + 16, m); regs(r + 26, c);
        s[32] = r[9]; s[33] = r[8]; s[40] = static_cast<uint8_t>(c0(r));
        if (k >= mel) s[38] = static_cast<uint8_t>(60);
        std::memcpy(&s[42], c, 5); std::memcpy(&s[47], m, 5);
        b.insert(b.end(), s.begin(), s.end());
    }
    return b;
}
static B opli(int drum, int key) { B b(14 + 66), w = wopl(3, 1, 0); std::memcpy(&b[0], "WOPL3-INST\0", 11); b[11] = 3; b[13] = static_cast<uint8_t>(drum); std::memcpy(&b[14], &w[19 + 34], 66); b[52] = static_cast<uint8_t>(key); return b; }
static B tmb() { B b(3328); for (int i = 0; i < 128; ++i) { eleven(apg(i), &b[13 * i]); b[13 * i + 11] = apg(i)[8]; eleven(apg(i), &b[13 * (128 + i)]); b[13 * (128 + i) + 11] = 60; } return b; }
static B ibk() { B b(4 + 2048 + 1152); std::memcpy(&b[0], "IBK\x1A", 4); for (int i = 0; i < 128; ++i) eleven(apg(i), &b[4 + 16 * i]); return b; }
// a Miles bank: 128 instruments and the drums 35 to 81, every fourth sound with four operators
static B miles(bool backwards)
{
    const int all = 128 + 47; B b(6 * all + 2); b[6 * all] = b[6 * all + 1] = 255;
    for (int k = 0; k < all; ++k) {
        const int i = backwards ? all - 1 - k : k, drum = i >= 128; uint8_t* h = &b[6 * i];
        h[0] = static_cast<uint8_t>(drum ? 35 + i - 128 : i); h[1] = drum ? 127 : 0; put16(b, 6 * i + 2, static_cast<unsigned>(b.size()));
        const uint8_t* r = apg(i & 127); B s(i % 4 == 3 ? 25 : 14); s[0] = static_cast<uint8_t>(s.size()); s[2] = drum ? 60 : r[8];
        regs(r + 16, &s[3]); s[8] = static_cast<uint8_t>(c0(r)); regs(r + 26, &s[9]);
        if (s.size() == 25) { regs(r + 26, &s[14]); s[19] = 0x0F; regs(r + 16, &s[20]); if (i & 4) s[8] |= 0x80; }
        b.insert(b.end(), s.begin(), s.end());
    }
    return b;
}
static B sbi() { B b(52); std::memcpy(&b[0], "SBI\x1A", 4); eleven(apg(5), &b[36]); return b; }
static void bnkop(const uint8_t* q, uint8_t* p, unsigned c) { const uint8_t v[13] = { uint8_t(q[1] >> 6), uint8_t(q[0] & 15), uint8_t(c >> 1), uint8_t(q[2] >> 4), uint8_t(q[3] >> 4), uint8_t(q[0] >> 5 & 1), uint8_t(q[2] & 15), uint8_t(q[3] & 15), uint8_t(q[1] & 63), uint8_t(q[0] >> 7), uint8_t(q[0] >> 6 & 1), uint8_t(q[0] >> 4 & 1), uint8_t(!(c & 1)) }; std::memcpy(p, v, 13); }
static B bnk(int n)
{
    B b(28 + 42 * static_cast<size_t>(n)); b[0] = 1; std::memcpy(&b[2], "ADLIB-", 6); put16(b, 8, n); put16(b, 10, n); put16(b, 12, 28); put16(b, 16, 28 + 12 * n);
    for (int i = 0; i < n; ++i) {   // the sounds lie in the reverse order, so the list's own numbers matter
        put16(b, 28 + 12 * i, n - 1 - i); b[30 + 12 * i] = 1;
        uint8_t* p = &b[28 + 12 * n + 30 * (n - 1 - i)]; const uint8_t* r = apg(i % 128); uint8_t m[5], c[5]; regs(r + 16, m); regs(r + 26, c);
        bnkop(m, p + 2, c0(r)); bnkop(c, p + 15, c0(r)); p[28] = m[4]; p[29] = c[4];
    }
    return b;
}
static B dx7bank(int seed) { B b(4104); const uint8_t h[6] = { 0xF0, 0x43, 0, 9, 0x20, 0 }; std::memcpy(&b[0], h, 6); unsigned s = 0; for (int i = 0; i < 4096; ++i) s += b[6 + i] = static_cast<uint8_t>((i * 7 + seed) & 127); b[4102] = static_cast<uint8_t>((0u - s) & 127); b[4103] = 0xF7; return b; }
static B dx7one()
{
    B b(163); const uint8_t h[6] = { 0xF0, 0x43, 0, 0, 1, 0x1B }; std::memcpy(&b[0], h, 6);
    for (int o = 0; o < 6; ++o) { const uint8_t v[21] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 2, 1, 5, 3, 6, 77, 1, 17, 33, 14 }; std::memcpy(&b[6 + 21 * o], v, 21); }
    const uint8_t g[29] = { 50, 51, 52, 53, 54, 55, 56, 57, 21, 6, 1, 30, 31, 32, 33, 1, 4, 5, 24, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J' };
    std::memcpy(&b[6 + 126], g, 29); unsigned s = 0; for (int i = 0; i < 155; ++i) s += b[6 + i]; b[161] = static_cast<uint8_t>((0u - s) & 127); b[162] = 0xF7; return b;
}
static bool noted(const FmBankFile& f, const char* part) { for (const std::string& s : f.notes) if (s.find(part) != std::string::npos) return true; return false; }

static void formats()
{
    FmBankFile f; std::string e;
    for (int ver = 1; ver <= 3; ++ver) {
        const std::string v = "WOPL " + std::to_string(ver);
        const B w = wopl(ver, 2, 1);
        check(rd(w, "", f, e) && f.kind == FmBankKind::Wopl && f.tables.programs == 128 && f.tables.drums == 128, v + " is read: " + e);
        bool ok = true; for (int i = 0; i < 128; ++i) ok = ok && same(f, false, i, apg(i), 46, true);
        check(ok, v + " instruments"); check(f.tables.drum[40][6] == 60 && (f.tables.drum[40][1] & 1), v + " drum note"); check(noted(f, "several banks"), v + " says it has several banks");
    }
    { B w = wopl(3, 1, 0); uint8_t* s = &w[19 + 34]; w[17] = 3;                 // instrument 0: double voice; 1: four operators; 2: blank; 3: quieter; 4: drum mode
      const int c[4][3] = { { 0, 0, 0 }, { 0, 1, 0 }, { 1, 0, 0 }, { 1, 1, 0 } }; const uint8_t kd[4] = { 2, 1, 7, 0 }, k4[4] = { 6, 2, 8, 9 };
      s[39] = 3; s[35] = 12; s[34] = 0; s[37] = 0xFB; s[52 + 2] = 0x6A; s[57 + 2] = 0x6B; s[66 + 39] = 1; s[66 + 35] = 5; s[132 + 39] = 4; s[198 + 36] = 9; s[264 + 39] = 8;
      for (int k = 0; k < 4; ++k) { s[40] = static_cast<uint8_t>(c[k][0] | 6); s[41] = static_cast<uint8_t>(c[k][1] | 10); s[66 + 40] = s[40]; s[66 + 41] = s[41];
          check(rd(w, "", f, e), "WOPL four operators: " + e); const uint8_t* p = f.tables.prog[0]; const uint8_t* q = f.tables.prog[1];
          check(p[1] == 0x62 && p[2] == 4 && p[3] == kd[k] && p[4] == 3 && p[5] == 5 && p[7] == 123 && p[10] == 12 && p[40] == 0x6B && p[50] == 0x6A, "WOPL double voice");
          check(q[1] == 0x60 && q[2] == 4 && q[3] == k4[k] && q[10] == q[8], "WOPL four operators"); }
      check(!f.tables.has_prog[2] && f.tables.programs == 127 && noted(f, "127 of the 128") && noted(f, "no drums") && noted(f, "louder or softer") && noted(f, "drum mode"), "WOPL gaps are said"); }
    check(rd(opli(0, 0), "", f, e) && f.tables.programs == 1 && f.tables.drums == 0 && same(f, false, 0, apg(0), 46, true), "OPLI: " + e);
    check(rd(opli(1, 38), "", f, e) && f.tables.programs == 0 && f.tables.has_drum[38], "OPLI drum: " + e);
    check(!rd(opli(1, 0), "", f, e) && e.find("which key") != std::string::npos, "OPLI drum without a key");
    { bool ok = rd(tmb(), "X.Tmb", f, e); for (int i = 0; ok && i < 128; ++i) ok = std::memcmp(f.tables.prog[i], apg(i), 36) == 0; check(ok && f.tables.drum[40][6] == 60, "TMB equals the built-in Apogee set byte for byte: " + e); }
    check(!rd(tmb(), "x.bin", f, e), "TMB without its ending is refused");
    { bool ok = rd(ibk(), "", f, e); for (int i = 0; ok && i < 128; ++i) ok = same(f, false, i, apg(i), 38, false); check(ok && noted(f, "no drums"), "IBK: " + e); }
    check(rd(sbi(), "", f, e) && same(f, false, 0, apg(5), 38, false) && f.tables.programs == 1, "SBI: " + e);
    { B b = ibk(); const uint8_t x[6][3] = { { 0, 0xF4, 0 }, { 0, 7, 0 }, { 7, 5, 50 }, { 10, 0xFB, 0 }, { 33, 9, 50 }, { 0, 9, 200 } };   // drum voice, transpose, the drum's note
      for (int i = 0; i < 6; ++i) std::memcpy(&b[4 + 16 * i + 11], x[i], 3);
      check(rd(b, "", f, e) && f.tables.programs == 128 && noted(f, "2 sounds use the chip's own drum mode"), "IBK with drum voices: " + e);
      const auto is = [&](int i, int note, int off) { const uint8_t* r = f.tables.prog[i]; return (r[1] & 1) == (note ? 1 : 0) && r[6] == note && r[8] == (off & 255) && r[9] == (off >> 8 & 255); };
      check(is(0, 0, -12) && is(1, 0, 7), "IBK transpose"); check(is(2, 50, 0) && is(3, 0, -5), "IBK drum voices"); check(is(4, 0, 0) && is(5, 0, 0), "IBK: five bytes that are something else are left alone"); }
    for (int n = 47; n <= 52; ++n) {
        B b = sbi(); b[47] = 8; b[48] = 0xF4; b[49] = 45; b.resize(n);
        check(rd(b, "", f, e) && f.tables.prog[0][6] == (n >= 50 ? 45 : 0) && f.tables.prog[0][8] == (n == 49 ? 0xF4 : 0) && noted(f, "1 sound uses the chip's own drum mode") == (n >= 48), "SBI of " + std::to_string(n) + " bytes: " + e);
    }
    for (int back = 0; back < 2; ++back) {
        const char* name = back ? "Sample.AD" : "x.opl"; const B b = miles(back != 0);
        bool ok = rd(b, name, f, e) && f.kind == FmBankKind::Miles && f.notes.empty() && f.tables.programs == 128 && f.tables.drums == 47, four = ok;
        for (int i = 0; ok && i < 128; ++i) if (i % 4 != 3) { ok = f.tables.prog[i][1] == 0x60; f.tables.prog[i][1] = 0; ok = ok && same(f, false, i, apg(i), 38, true); }
        check(ok, std::string(name) + ": two operators: " + e);
        for (int i = 3; four && i < 128; i += 4) {
            const uint8_t* p = f.tables.prog[i]; const uint8_t* r = apg(i); const uint8_t k4[4] = { 6, 2, 8, 9 };
            four = p[1] == 0x60 && p[2] == 4 && p[3] == k4[(r[3] == 0 ? 2 : 0) + (i & 4 ? 1 : 0)] && p[4] == r[4] && p[5] == 0 && p[8] == r[8] && p[10] == r[8] && !std::memcmp(p + 16, r + 16, 20) && !std::memcmp(p + 36, r + 26, 10) && !std::memcmp(p + 46, r + 16, 10);
        }
        check(four, std::string(name) + ": four operators"); check(f.tables.has_drum[40] && (f.tables.drum[40][1] & 1) && f.tables.drum[40][6] == 60 && !f.tables.has_drum[34], std::string(name) + ": a drum plays its own note");
    }
    { B b = miles(false); check(!rd(b, "x.bin", f, e), "a Miles bank without its ending is refused");
      b[1] = 3; b[6 + 1] = 2; b[6 * 2] = 1; b[6 * 2 + 1] = 0; put16(b, 6 * 5 + 2, 7); const size_t at = b[6 * 6 + 2] | b[6 * 6 + 3] << 8; b[at] = 40;   // two other banks, a place inside the list, an effect
      check(rd(b, "x.opl", f, e) && f.tables.programs == 124 && !f.tables.has_prog[0] && f.tables.has_prog[1] && !f.tables.has_prog[2] && noted(f, "several banks") && noted(f, "1 sound is missing") && noted(f, "1 sound is a sound effect") && noted(f, "124 of the 128"), "Miles gaps are said: " + e);
      b[6 * 175] = b[6 * 175 + 1] = 0; b.resize(6 * 175 + 2); check(!rd(b, "x.opl", f, e) && e.find("no end") != std::string::npos, "a Miles bank whose list has no end is refused");
      B w = miles(false); for (int i = 0; i < 175; ++i) w[6 * i + 1] = 127; check(rd(w, "x.ad", f, e) && f.tables.programs == 0 && noted(f, "no instruments"), "Miles drums alone: " + e);
      check(!rd(B(2, 255), "x.ad", f, e) && e.find("no sounds") != std::string::npos, "an empty Miles bank is refused"); check(!rd(B(900, 'x'), "x.opl", f, e), "a foreign file named .opl is refused"); }
    { bool ok = rd(bnk(128), "", f, e); for (int i = 0; ok && i < 128; ++i) ok = same(f, false, i, apg(i), 38, false); check(ok, "BNK: " + e); }
    check(rd(bnk(200), "", f, e) && noted(f, "holds 200"), "BNK of 200: " + e);
    check(rd(dx7bank(1), "", f, e) && f.dx7.size() == 4096 && f.dx7[10] == 71 && noted(f, "32 voices: program numbers 1 to 32"), "DX7 of 32: " + e);
    { B b; for (int k = 0; k < 5; ++k) { const B x = dx7bank(k); b.insert(b.end(), x.begin(), x.end()); } check(rd(b, "", f, e) && f.dx7.size() == 16384 && noted(f, "more than 128"), "DX7, five banks"); }
    { B b = dx7bank(1); b[4102] ^= 1; check(rd(b, "", f, e) && noted(f, "check number"), "DX7 wrong check number"); }
    { const uint8_t w[17] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 2 | 1 << 2, 5 | 14 << 3, 3 | 6 << 2, 77, 1 | 17 << 1, 33 };
      const uint8_t g[12] = { 50, 51, 52, 53, 54, 55, 56, 57, 21, 6 | 1 << 3, 30, 31 };
      check(rd(dx7one(), "", f, e) && f.dx7.size() == 128 && !std::memcmp(&f.dx7[85], w, 17) && !std::memcmp(&f.dx7[102], g, 12) && f.dx7[116] == (1 | 4 << 1 | 5 << 4) && f.dx7[117] == 24 && !std::memcmp(&f.dx7[118], "ABCDEFGHIJ", 10), "DX7 single: " + e); }
    { B b(100); std::memcpy(&b[0], "WOPN2-BANK\0", 11); check(!rd(b, "", f, e) && e.find("another FM chip") != std::string::npos, "WOPN is refused"); }
    f.format = "kept"; check(!rd(B(50, 'x'), "", f, e) && f.format == "kept" && !fm_bank_file_read(nullptr, 0, "", f, e), "foreign and empty files are refused, the old bank stays");
}

static void damaged(const B& op2)
{
    struct Case { const char* name; B b; size_t need; };
    const Case all[] = { { "a.op2", op2, 8 + 175 * 36 }, { "a.wopl", wopl(3, 1, 1), 19 + 68 + 256 * 66 }, { "a.wopl", wopl(2, 1, 1), 19 + 68 + 256 * 62 }, { "a.opli", opli(0, 0), 76 }, { "a.tmb", tmb(), 3328 },
                         { "a.ibk", ibk(), 2052 }, { "a.sbi", sbi(), 47 }, { "a.bnk", bnk(128), 0 }, { "a.syx", dx7bank(3), 4103 }, { "a.syx", dx7one(), 162 }, { "a.ad", miles(true), 0 }, { "a.OPL", miles(false), 0 } };
    uint32_t rnd = 12345;
    for (const Case& c : all) {
        size_t wrong = 0;
        for (size_t n = 0; n < c.b.size(); ++n) {
            FmBankFile f; std::string e;
            const bool ok = fm_bank_file_read(g_guard.put(c.b.data(), n), n, c.name, f, e);
            if (c.need ? ok != (n >= c.need) : (ok && f.notes.empty())) ++wrong;
            if (!ok && (e.empty() || e[e.size() - 1] != '.')) ++wrong;
        }
        check(wrong == 0, std::string(c.name) + " cut at every length: " + std::to_string(wrong) + " wrong answers");
        for (int k = 0; k < 3000; ++k) {   // wrong counts and offsets: random bytes in the first 64, then anywhere; read against the unreadable page
            B b = c.b; for (int j = 0; j < 4; ++j) { rnd = rnd * 1664525u + 1013904223u; b[(rnd >> 8) % (k & 1 ? 64 % b.size() + 1 : b.size())] = static_cast<uint8_t>(rnd >> 24); }
            FmBankFile f; std::string e; (void)rd(b, c.name, f, e);
        }
    }
    check(true, "random damage"); FmBankFile f; std::string e;
    const B big(kFmBankFileMax + 1); check(!fm_bank_file_read(big.data(), big.size(), "", f, e) && e.find("too large") != std::string::npos, "a huge file is refused");
}

static uint64_t play(int gm_sel, bool drum, int n)
{
    fmsynth_reset(); fmsynth_set(0x0C00, -1, 1); fmsynth_set(0x0C04, -1, 1); (void)fm_altbank_select(gm_sel, 0);
    std::vector<int16_t> b(2 * 512); fmsynth_render_s16(b.data(), 512); fmsynth_render_s16(b.data(), 512);
    const uint8_t ch = drum ? 9 : 0;
    if (!drum) fmsynth_event(0xC0, static_cast<uint8_t>(n), 0, 0);
    fmsynth_event(static_cast<uint8_t>(0x90 | ch), static_cast<uint8_t>(drum ? n : 57), 100, 0);
    uint64_t h = 1469598103934665603ull; bool any = false;
    for (int k = 0; k < 16; ++k) {
        if (k == 10) fmsynth_event(static_cast<uint8_t>(0x80 | ch), static_cast<uint8_t>(drum ? n : 57), 0, 0);
        fmsynth_render_s16(b.data(), 512); for (int16_t v : b) { h = (h ^ static_cast<uint16_t>(v)) * 1099511628211ull; any = any || v != 0; }
    }
    return any ? h : 0;
}

static void sound(const B& op2)
{
    FmBankFile f, g; std::string e;
    check(rd(op2, "", f, e) && f.tables.programs == 128 && f.tables.drums == 47 && f.notes.empty(), "DMXOPL's file is read whole: " + e);
    int rec = 0;
    for (int i = 0; i < 175; ++i) { const uint8_t* w = g_hyb_dmx_data + (i < 128 ? g_hyb_dmx_prog[i] : g_hyb_dmx_drum[i - 128]); if (std::memcmp(i < 128 ? f.tables.prog[i] : f.tables.drum[35 + i - 128], w, 16 + 10 * w[2])) ++rec; }
    check(rec == 0, "DMXOPL's file gives the built-in records: " + std::to_string(rec) + " of 175 differ");
    if (fmsynth_init(44100) != 0) { std::printf("ERROR: the engine did not start\n"); std::exit(2); }
    fm_altbank_file(&f.tables);
    int diff = 0, silent = 0;
    for (int i = 0; i < 175; ++i) { const bool d = i >= 128; const int n = d ? 35 + i - 128 : i; const uint64_t a = play(0, d, n), b = play(5, d, n); if (a != b) ++diff; if (!a) ++silent; }
    check(diff == 0, "DMXOPL from its file sounds as the built-in one: " + std::to_string(diff) + " of 175 differ"); check(silent == 0, "every sound sounds: " + std::to_string(silent) + " silent");
    B c = op2; c[8 + 36 * 30 + 4 + 5] ^= 8;   // program 31's modulator level
    check(rd(c, "", g, e), "the changed file is read"); fm_altbank_file(&g.tables);
    int ch = 0; for (int i = 0; i < 128; ++i) if (play(0, false, i) != play(5, false, i)) ch += i == 30 ? 1 : 100;
    check(ch == 1, "one changed sound is found, and only that one (" + std::to_string(ch) + ")");
    // what the file lacks: the default set
    check(rd(opli(0, 0), "", g, e), "one sound"); fm_altbank_file(&g.tables);
    fmsynth_reset();
    const auto dflt = [](bool d, int n) { fm_altbank_file(nullptr); return play(5, d, n); };
    const uint64_t a = play(5, false, 40), dr = play(5, true, 38), own = play(5, false, 0), a0 = dflt(false, 40), dr0 = dflt(true, 38), own0 = dflt(false, 0);
    check(a && dr && a == a0 && dr == dr0 && own != own0, "a bank of one sound: that one is played, the others are the default set's");
    fmsynth_shutdown();
}

class Fm : public synths::FmCore {
public:
    ~Fm() override { test_close(); }
    void run(int blocks) { std::vector<int16_t> b(128); for (int k = 0; k < blocks; ++k) { render(b.data(), 64); clock_ += 64.0 * kClockHz / setting(synths::kFmRateHz); } }
    double clock_ = 0;
    double now_frames() const override { return clock_; }
    bool load_ticks(int64_t&) const override { return false; }
    int64_t load_ticks_per_s() const override { return 0; }
    uint32_t thread_tag() const override { return 1; }
    void sleep_ms(unsigned) override {}
    bool start_sink(std::string& error, std::string&) override { error = "no sound output (offline test)"; return false; }
    void stop_sink() override {}
    double sink_queued_frames() override { return 0; }
    void note_sink_lost(bool) override {}
    const char* reopen_sentence() const override { return ""; }
    void add_dropped(uint64_t) override {}
    uint64_t dropped_count() const override { return 0; }
    void reset_output_counters() override {}
    void settings_changed() override {}
    void refused_on_release() override {}
    void reset_input() override {}
    void close_output() override {}
};
// what a program sounds like with General MIDI off, in the player's own output just started; voices = the file's
static B g_dx7(16384);   // the FM-1's own 128 voices, as a DX7 packs them
static const uint8_t* g_file = nullptr; static unsigned g_voices = 0;
// Every run begins with the same voice in all channels: a voice's vibrato runs on into the next one, so the factory set itself sounds different in
// 36 of its programs after another voice (measured 9:55 PM 12-23).
static uint64_t dx7play(int n)
{
    Fm fm; fm.put_setting(0x0C00, 0); if (!fm.test_open()) { std::printf("ERROR: the output did not start\n"); std::exit(2); }
    fm_dx7_file(&g_dx7[128 * 95], 1); fm_dx7_reload(); std::vector<int16_t> b(2 * 512); for (int k = 0; k < 20; ++k) fmsynth_render_s16(b.data(), 512);
    fm_dx7_file(g_file, g_voices); fmsynth_event(0xC0, static_cast<uint8_t>(n), 0, 0); fmsynth_render_s16(b.data(), 512); fmsynth_render_s16(b.data(), 512);
    fmsynth_event(0x90, 57, 100, 0);
    uint64_t h = 1469598103934665603ull; bool any = false;
    for (int k = 0; k < 24; ++k) {
        if (k == 14) fmsynth_event(0x80, 57, 0, 0);
        fmsynth_render_s16(b.data(), 512); for (int16_t v : b) { h = (h ^ static_cast<uint16_t>(v)) * 1099511628211ull; any = any || v != 0; }
    }
    fm.test_close(); return any ? h : 0;
}
static B dx7file(int first, bool backwards)   // 32 of them as a DX7 file
{
    B b(4104); const uint8_t h[6] = { 0xF0, 0x43, 0, 9, 0x20, 0 }; std::memcpy(&b[0], h, 6); unsigned s = 0;
    for (int k = 0; k < 32; ++k) std::memcpy(&b[6 + 128 * k], &g_dx7[128 * (first + (backwards ? 31 - k : k))], 128);
    for (int k = 0; k < 4096; ++k) s += b[6 + k];
    b[4102] = static_cast<uint8_t>((128 - (s & 127)) & 127); b[4103] = 0xF7; return b;
}
static void dx7sound()
{
    check(preset_factory_decode(&g_dx7[0], 16384) == 16384, "the factory voices");
    std::vector<uint64_t> own; g_file = nullptr; g_voices = 0; for (int k = 0; k < 128; ++k) own.push_back(dx7play(k));
    int differ = 0; for (int k = 0; k < 32; ++k) differ += own[k] != own[95 - k];
    check(differ >= 30, "the factory voices sound different from each other: " + std::to_string(differ));
    FmBankFile f; std::string e; check(rd(dx7file(64, true), "", f, e) && f.notes.size() == 1, "a file of the factory's voices 65 to 96, backwards: " + e);
    g_file = &f.dx7[0]; g_voices = 32; int same = 0, rest = 0;
    for (int k = 0; k < 32; ++k) same += own[95 - k] != 0 && dx7play(k) == own[95 - k];
    for (int k = 32; k < 128; ++k) rest += own[k] != 0 && dx7play(k) == own[k];
    check(same == 32, "a DX7 file's voices sound as the factory's same voices, bit for bit: " + std::to_string(same) + " of 32");
    check(rest == 96, "programs above the file's last voice are the factory's: " + std::to_string(rest) + " of 96");
    g_file = &f.dx7[0]; g_voices = 1; check(own[1] != 0 && dx7play(0) == own[95] && dx7play(1) == own[1], "a file of one voice");
    g_file = &g_dx7[0]; g_voices = 128; same = 0; for (int k = 0; k < 128; ++k) same += dx7play(k) == own[k]; check(same == 128, "all the factory's voices as a file: " + std::to_string(same) + " of 128");
    B loud(128 * 128); unsigned r = 5; for (uint8_t& v : loud) { r = r * 1664525u + 1013904223u; v = static_cast<uint8_t>((r >> 20) & 127); }
    g_file = &loud[0]; g_voices = 128; for (int k = 0; k < 128; ++k) (void)dx7play(k); check(true, "random voices");
    g_file = nullptr; g_voices = 0; check(own[3] != 0 && dx7play(3) == own[3], "without the file: the factory's voice again");
}

static void live(const B& op2, const std::string& path)
{
    Fm fm; std::string e;
    if (!fm.test_open()) { std::printf("ERROR: the output did not start\n"); std::exit(2); }
    std::atomic<bool> stop{ false }; std::atomic<int> gave{ 0 };
    std::thread t([&] { int k = 0; while (!stop.load()) { std::shared_ptr<FmBankFile> f = std::make_shared<FmBankFile>(); std::string x; B b = op2; b[8 + 9] = static_cast<uint8_t>(++k); if (fm_bank_file_read(b.data(), b.size(), "", *f, x)) { fm.set_bank_file(f); ++gave; } if (k % 7 == 0) fm.set_bank_file(nullptr); } });
    for (int k = 0; k < 3000 || gave.load() < 200; ++k) { if (k % 5 == 0) { fmsynth_event(0x90, static_cast<uint8_t>(40 + k % 40), 90, 0); fmsynth_event(0x80, static_cast<uint8_t>(40 + (k + 20) % 40), 0, 0); } fm.run(1); if (k > 200000) break; }
    stop.store(true); t.join(); check(gave.load() >= 200, "banks changed while playing: " + std::to_string(gave.load()));
    fm.put_setting(0x0C04, 8); fm.run(8); check(fm.test_altbank(0) == 5, "the choice from a file selects its set");
    // the core's call by path, from another thread while notes play; then a file that is gone, damaged and of the DX7
    const std::string bad = "fm_bank_file_test.tmp";
    const auto put = [&](const B& b) { std::FILE* h = std::fopen(bad.c_str(), "wb"); if (h) { std::fwrite(b.data(), 1, b.size(), h); std::fclose(h); } };
    fm.put_setting(0x0C04, 2); fm.put_setting(0x0C00, 0); stop = false; int fine = 0;
    std::thread u([&] { std::string x; for (int k = 0; k < 60; ++k) if (fm.load_bank_file(path, x)) ++fine; stop = true; });
    for (int k = 0; !stop.load() || k < 500; ++k) { if (k % 5 == 0) fmsynth_event(0x90, static_cast<uint8_t>(40 + k % 40), 90, 0); fm.run(1); }
    u.join(); fm.run(8);
    synths::FmBankState st = fm.bank_file();
    check(fine == 60 && st.loaded && st.name == "dmxopl.op2" && fm.setting(0x0C00) == 1 && fm.setting(0x0C04) == 8 && fm.test_altbank(0) == 5, "a file by its path, changed while notes play: " + std::to_string(fine) + " of 60");
    std::remove(bad.c_str()); check(!fm.load_bank_file(bad, e) && e.find("could not be opened") != std::string::npos && fm.bank_file().path == path, "a missing file changes nothing: " + e);
    put(B(op2.begin(), op2.begin() + 900)); check(!fm.load_bank_file(bad, e) && e.find("cut short") != std::string::npos && fm.bank_file().loaded, "a damaged file changes nothing: " + e);
    put(B(4000, 0xF0)); check(!fm.load_bank_file(bad, e) && e.find("DX7") != std::string::npos && fm.bank_file().loaded && fm.file_choice() == 1, "a file without DX7 sounds changes nothing: " + e);
    fm.restore_bank_file(bad); st = fm.bank_file(); check(!st.loaded && st.path == bad && st.error.find("plays instead.") != std::string::npos && fm.setting(0x0C04) == 8, "a saved file that cannot play is told: " + st.error);
    fm.put_setting(0x0C04, 2); fm.restore_bank_file(path); check(!fm.bank_file().loaded && fm.bank_file().path == path, "another set: the path alone is kept");
    fm.put_setting(0x0C04, 8); fm.run(8); check(fm.bank_file().loaded && fm.test_altbank(0) == 5, "the value given after the path plays the file");
    // a DX7 file, changed 60 times from another thread while notes play; the voice in the channel follows without a new program
    put(dx7file(64, true)); fm.put_setting(0x0C04, 2); stop = false; fine = 0;
    std::thread w([&] { std::string x; for (int k = 0; k < 60; ++k) { if (fm.load_bank_file(k & 1 ? path : bad, x)) ++fine; } if (fm.load_bank_file(bad, x)) ++fine; stop = true; });
    for (int k = 0; !stop.load() || k < 500; ++k) { if (k % 5 == 0) fmsynth_event(static_cast<uint8_t>(0x90 | (k / 5 % 16)), static_cast<uint8_t>(40 + k % 40), 90, 0); if (k % 7 == 0) fmsynth_event(static_cast<uint8_t>(0xC0 | (k % 16)), static_cast<uint8_t>(k % 128), 0, 0); fm.run(1); }
    w.join(); fm.run(40); st = fm.bank_file();
    check(fine == 61 && st.loaded && st.dx7 && fm.file_choice() == 2 && fm.setting(0x0C00) == 0 && fm.setting(0x0C04) == 2 && fm.setting(synths::kFmPartBank) == synths::kFmPartFromFile && fm.test_altbank(1) == 5, "a DX7 file, changed while notes play: " + std::to_string(fine) + " of 61");
    const auto in_part = [&](int voice) { return fm_dx7_test_part(3, &g_dx7[128 * voice]) == 1; };
    fmsynth_event(0xC3, 5, 0, 0); fm.run(40); check(in_part(90), "program 6 is the file's sixth voice");
    put(dx7file(0, false)); check(fm.load_bank_file(bad, e), "a second DX7 file"); fm.run(40); check(in_part(5), "the second file's voice without a new program");
    fm.put_setting(synths::kFmPartBank, 0); fm.run(40); check(fm.file_choice() == 0 && in_part(5), "the factory voices end the file");
    put(dx7file(64, true)); fm.restore_bank_file(bad); check(!fm.bank_file().loaded, "the path alone"); fm.put_setting(synths::kFmPartBank, synths::kFmPartFromFile); fm.run(40); check(fm.bank_file().loaded && in_part(90), "the value given after the path plays the DX7 file");
    { Fm two; two.put_setting(0x0C00, 0); two.put_setting(synths::kFmPartBank, synths::kFmPartFromFile); two.restore_bank_file(bad); fm.test_close();
      check(two.test_open(), "a second start"); two.run(40); check(two.file_choice() == 2 && fm_dx7_test_part(3, &g_dx7[128 * 95]) == 1, "a restored DX7 file plays from the first program"); two.test_close(); }
    put(op2); check(fm.test_open(), "a third start"); fm.restore_bank_file(bad); fm.run(40); st = fm.bank_file(); check(!st.loaded && st.dx7 && st.error.find("factory DX7 voices play instead.") != std::string::npos, "another kind of file under the same name: " + st.error);
    check(fm.load_bank_file(bad, e) && fm.file_choice() == 1 && fm.setting(0x0C00) == 1 && fm.setting(synths::kFmPartBank) == 0, "chosen again it plays as what it is");
    std::remove(bad.c_str());
    fm.test_close();
}

int main(int argc, char** argv)
{
    std::FILE* h = argc >= 2 ? std::fopen(argv[1], "rb") : nullptr;
    if (!h) { std::printf("ERROR: DMXOPL's OP2 file is needed\n"); return 2; }
    B op2(20000); op2.resize(std::fread(&op2[0], 1, op2.size(), h)); std::fclose(h);
    if (op2.size() < 8 + 175 * 36) { std::printf("ERROR: the file is too short\n"); return 2; }
    formats(); damaged(op2); sound(op2); dx7sound(); live(op2, argv[1]);
    for (int i = 2; i < argc; ++i) {
        B b(kFmBankFileMax + 1); std::FILE* x = std::fopen(argv[i], "rb"); if (!x) { std::printf("ERROR: cannot open %s\n", argv[i]); return 2; }
        b.resize(std::fread(&b[0], 1, b.size(), x)); std::fclose(x); FmBankFile f; std::string e; const bool ok = fm_bank_file_read(b.data(), b.size(), argv[i], f, e);
        check(ok, std::string(argv[i]) + ": " + e); if (ok) std::printf("%s: %s, %u instruments, %u drums\n", argv[i], f.format.c_str(), f.tables.programs, f.tables.drums);
        for (const std::string& s : f.notes) std::printf("  %s\n", s.c_str());
    }
    std::printf("%s: %d checks passed, %d failed\n", g_bad ? "FAIL" : "PASS", g_ok, g_bad);
    return g_bad ? 1 : 0;
}

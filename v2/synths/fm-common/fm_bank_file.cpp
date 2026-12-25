// fm_bank_file.cpp: see fm_bank_file.h. Own code, GPL-3.0; no other reader's code was copied.
// Where the layouts come from is said at each reader. [MEMORY] = known from the format's common description, not looked up for this work.
#include "fm_bank_file.h"
#include <cstring>

namespace midibn {
namespace {

typedef const uint8_t* Bytes;
unsigned le16(Bytes p) { return p[0] | (p[1] << 8); }
unsigned be16(Bytes p) { return (p[0] << 8) | p[1]; }
uint32_t le32(Bytes p) { return p[0] | (p[1] << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }
int s16(unsigned v) { return v >= 0x8000u ? static_cast<int>(v) - 0x10000 : static_cast<int>(v); }
int s8(unsigned v) { return v >= 0x80u ? static_cast<int>(v) - 0x100 : static_cast<int>(v); }
std::string num(size_t n) { return std::to_string(static_cast<unsigned long>(n)); }

// Level balance, in the engine's trim steps (0.188 dB, louder sets are turned down more). The DMX figures are FM1's measured ones for DMXOPL
// (firmware/tools/hybconv/hybconv.py), used for every OP2 file so that DMXOPL's own file sounds exactly as the built-in set. The others are
// FM1's figures for other OPL sets: 38 (as the built-in Apogee set), 46 and 58 (The Fat Man set's melodic figure and the middle of its drums).
const int kTrimDmxMelodic = 57, kTrimMelodic = 38, kTrimWoplMelodic = 46, kTrimDrum = 58;
const uint8_t kTrimDmxDrum[47] = { 48, 65, 38, 63, 38, 73, 56, 38, 55, 38, 54, 51, 54, 55, 45, 52, 38, 38, 38, 38, 46, 46, 65, 67,
                                   47, 49, 62, 38, 64, 64, 49, 49, 38, 38, 54, 38, 47, 47, 62, 50, 39, 39, 48, 47, 65, 38, 38 };
int dmx_layer_trim(int note)
{
    switch (note) { case 38: return 13; case 60: return 19; case 61: return 4; case 62: return 17; case 67: case 68: return 2; default: return 0; }
}

struct Op { uint8_t r20, r40, r60, r80, wave; };   // the OPL chip's registers 20 (character), 40 (level), 60, 80 (envelope), E0 (waveform)

struct Voice {                                     // one instrument, before it becomes a record
    Op op[4];                                      // modulator, carrier, second modulator, second carrier
    int nops = 2;
    bool dbl = false;                              // two separate two-operator voices (else four operators in one voice)
    unsigned c0a = 0, c0b = 0;                     // register C0: bit 0 = added together, bits 1-3 = feedback
    int offa = 0, offb = 0, fixed = -1, fine = 128, trim = 0;
    unsigned flags = 0;                            // HYB_HF_DEEPTREM / DEEPVIB / DMXPITCH / delayed vibrato (hyb_voice.h)
    Voice() { std::memset(op, 0, sizeof op); }
};

int fold(int off) { while (off > 96) off -= 12; while (off < -96) off += 12; return off; }   // the engine folds notes by octaves too

void put_op(uint8_t* o, const Op& s)
{
    std::memset(o, 0, 10);
    o[0] = static_cast<uint8_t>((s.wave & 7u) | ((s.r20 & 0x80u) ? 0x40u : 0u) | ((s.r20 & 0x40u) ? 0x80u : 0u));
    o[1] = static_cast<uint8_t>(((s.r20 >> 5) & 1u) | (((s.r20 >> 4) & 1u) << 1));
    o[4] = s.r60;
    o[5] = static_cast<uint8_t>(s.r80 >> 4);
    o[6] = static_cast<uint8_t>((s.r80 & 15u) << 4);
    o[7] = static_cast<uint8_t>(s.r40 & 0xC0u);
    o[8] = static_cast<uint8_t>(s.r40 & 63u);
    o[9] = static_cast<uint8_t>(s.r20 & 15u);
}

// The record as FM1's tools/hybconv writes it (HYBRID_PATCH.md; read by hyb_voice_start). Connection numbers: hyb_kernel.
void put_record(uint8_t* r, const Voice& v)
{
    std::memset(r, 0, FM_BANK_FILE_REC);
    const unsigned a = v.c0a & 1u, b = v.c0b & 1u;
    static const uint8_t kDouble[4] = { 2, 1, 7, 0 }, kFour[4] = { 6, 2, 8, 9 };
    r[1] = static_cast<uint8_t>(v.flags | (v.fixed >= 0 ? 1u : 0u) | (v.dbl ? 2u : 0u));
    r[2] = static_cast<uint8_t>(v.nops);
    r[3] = v.nops == 2 ? static_cast<uint8_t>(a ? 0 : 1) : (v.dbl ? kDouble : kFour)[a * 2 + b];
    r[4] = static_cast<uint8_t>((v.c0a >> 1) & 7u);
    r[5] = v.nops == 4 ? static_cast<uint8_t>((v.c0b >> 1) & 7u) : 0;
    r[6] = static_cast<uint8_t>(v.fixed >= 0 ? v.fixed & 127 : 0);
    r[7] = static_cast<uint8_t>(v.fine);
    const unsigned oa = static_cast<unsigned>(fold(v.offa)) & 0xFFFFu, ob = v.nops == 4 ? static_cast<unsigned>(fold(v.offb)) & 0xFFFFu : 0u;
    r[8] = static_cast<uint8_t>(oa); r[9] = static_cast<uint8_t>(oa >> 8);
    r[10] = static_cast<uint8_t>(ob); r[11] = static_cast<uint8_t>(ob >> 8);
    r[15] = static_cast<uint8_t>(v.trim > 255 ? 255 : v.trim);
    for (int k = 0; k < v.nops; ++k) put_op(r + 16 + 10 * k, v.op[k]);
}

void add(FmBankFile& f, bool drum, unsigned at, const Voice& v)
{
    if (at > 127u) return;
    uint8_t& has = drum ? f.tables.has_drum[at] : f.tables.has_prog[at];
    if (!has) { has = 1; ++(drum ? f.tables.drums : f.tables.programs); }
    put_record(drum ? f.tables.drum[at] : f.tables.prog[at], v);
}

bool cut(std::string& e, const char* what, size_t size, size_t need)
{
    e = std::string("This ") + what + " is damaged or cut short: it should be at least " + num(need) + " bytes long, but it is " + num(size) + ".";
    return false;
}

void count_note(FmBankFile& f, size_t n, const char* one, const char* many)
{
    if (n == 1) f.notes.push_back(std::string("1 sound ") + one);
    else if (n) f.notes.push_back(num(n) + " sounds " + many);
}

// The 11 register bytes that SBI, IBK and TMB share: modulator then carrier for each of 20, 40, 60, 80, E0, then C0.
// TMB's order is that of the TIMBRE structure in Apogee's published AL_MIDI.C; SBI's and IBK's: see from_creative.
Voice from_eleven(Bytes p)
{
    Voice v;
    for (int k = 0; k < 2; ++k) { const Op o = { p[k], p[2 + k], p[4 + k], p[6 + k], p[8 + k] }; v.op[k] = o; }
    v.c0a = p[10];
    return v;
}

// OP2, Doom's GENMIDI lump: "#OPL_II#", 175 instruments of 36 bytes (128 programs, drum notes 35 to 81), 175 names of 32 bytes. Layout as FM1's
// op2_read.py reads DMXOPL's own file. Doom takes a sound's loudness from the note alone, not from the carrier's stored level: so does this.
bool read_op2(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    const size_t need = 8 + 175 * 36;   // the names behind it are not needed
    if (n < need) return cut(e, "Doom OP2 bank", n, need);
    for (int i = 0; i < 175; ++i) {
        const Bytes p = d + 8 + 36 * i;
        const unsigned fl = le16(p);
        Voice v;
        v.dbl = (fl & 4u) != 0;
        v.nops = v.dbl ? 4 : 2;
        int quiet = 255;
        for (int k = 0; k < v.nops / 2; ++k) {
            const Bytes q = p + 4 + 16 * k;     // modulator 6, C0, carrier 6, unused, s16 note offset
            const Op m = { q[0], static_cast<uint8_t>((q[4] & 0xC0u) | (q[5] & 63u)), q[1], q[2], q[3] };
            const Op c = { q[7], static_cast<uint8_t>(q[11] & 0xC0u), q[8], q[9], q[10] };
            v.op[2 * k] = m; v.op[2 * k + 1] = c;
            if ((q[12] & 63) < quiet) quiet = q[12] & 63;
            (k ? v.c0b : v.c0a) = q[6];
            (k ? v.offb : v.offa) = s16(le16(q + 14));
        }
        v.fine = p[2];
        v.flags = 0x80u | ((fl & 2u) ? 0x10u : 0u);
        const bool drum = i >= 128;
        const int note = 35 + i - 128;
        v.trim = drum ? kTrimDmxDrum[i - 128] + 4 * quiet + dmx_layer_trim(note) : kTrimDmxMelodic;
        if (fl & 1u) v.fixed = p[3] & 127;
        uint8_t* rec = drum ? f.tables.drum[note] : f.tables.prog[i];
        add(f, drum, static_cast<unsigned>(drum ? note : i), v);
        rec[6] = static_cast<uint8_t>(p[3] & 127);   // kept without the flag too (the engine ignores it), as the built-in set's records
    }
    return true;
}

// One WOPL / OPLI instrument (at least 62 bytes): names and numbers as in FM1's wopl_read.py, checked there against two real WOPL files.
struct WoplCount { size_t vel, rhythm, banks; };
bool wopl_voice(Bytes b, unsigned chip, bool drum, Voice& v, WoplCount& c)
{
    const unsigned fl = b[39];
    if (fl & 4u) return false;                      // blank
    if (b[36] != 0) ++c.vel;
    if (fl & 0x38u) ++c.rhythm;
    Op o[4];
    for (int k = 0; k < 4; ++k) { const Bytes q = b + 42 + 5 * k; const Op x = { q[0], q[1], q[2], q[3], q[4] }; o[k] = x; }
    v.op[0] = o[1]; v.op[1] = o[0]; v.op[2] = o[3]; v.op[3] = o[2];   // the file has each carrier first
    v.c0a = b[40]; v.c0b = b[41];
    v.offa = s16(be16(b + 32));
    v.dbl = (fl & 2u) != 0;                         // "double voice" files set this bit with or without the four-operator bit [MEMORY]
    v.nops = (fl & 3u) ? 4 : 2;
    v.offb = v.dbl ? s16(be16(b + 34)) : v.offa;    // a true four-operator sound has one pitch
    if (v.dbl) v.fine = (128 + s8(b[37])) & 255;
    v.flags = ((chip & 1u) ? 0x20u : 0u) | ((chip & 2u) ? 0x40u : 0u);
    if (b[38] > 0 && b[38] < 128) v.fixed = b[38];
    v.trim = drum ? kTrimDrum : kTrimWoplMelodic;
    return true;
}

void wopl_notes(FmBankFile& f, const WoplCount& c)
{
    count_note(f, c.vel, "is meant to be a little louder or softer than it plays here.", "are meant to be a little louder or softer than they play here.");
    count_note(f, c.rhythm, "uses the chip's own drum mode, which is only approximated.", "use the chip's own drum mode, which is only approximated.");
    if (c.banks) f.notes.push_back("The file holds several banks. Only the first one for instruments and the first one for drums are used.");
}

bool read_wopl(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    if (n < 19) return cut(e, "WOPL bank", n, 19);
    const unsigned ver = le16(d + 11), mel = be16(d + 13), perc = be16(d + 15), chip = d[17];
    if (ver < 1 || ver > 3) { e = "This WOPL bank is damaged or of a newer kind (version " + num(ver) + ") that cannot be read."; return false; }
    if (mel + perc == 0) { e = "This WOPL bank holds no sounds."; return false; }
    const size_t one = ver >= 3 ? 66 : 62, start = 19 + (ver >= 2 ? 34 * static_cast<size_t>(mel + perc) : 0);
    const size_t need = start + 128 * one * static_cast<size_t>(mel + perc);   // at most 1.2 GB: fits 32 bits
    if (n < need) return cut(e, "WOPL bank", n, need);
    WoplCount c = { 0, 0, static_cast<size_t>(mel > 1 || perc > 1) };
    for (int drum = 0; drum < 2; ++drum) {
        if ((drum ? perc : mel) == 0) continue;
        const Bytes base = d + start + (drum ? 128 * one * mel : 0);
        for (unsigned i = 0; i < 128; ++i) {
            Voice v;
            if (wopl_voice(base + one * i, chip, drum != 0, v, c)) add(f, drum != 0, i, v);
        }
    }
    wopl_notes(f, c);
    return true;
}

// OPLI, one WOPL instrument: "WOPL3-INST\0", version (little-endian), 1 = a drum, the instrument [MEMORY].
bool read_opli(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    if (n < 14 + 62) return cut(e, "OPLI instrument", n, 14 + 62);
    const unsigned ver = le16(d + 11);
    if (ver < 1 || ver > 3) { e = "This OPLI instrument is damaged or of a newer kind (version " + num(ver) + ") that cannot be read."; return false; }
    WoplCount c = { 0, 0, 0 };
    Voice v;
    const bool drum = d[13] != 0;
    const unsigned key = d[14 + 38];
    if (!wopl_voice(d + 14, 0, drum, v, c)) { e = "This OPLI file holds an empty instrument."; return false; }
    if (drum && (key == 0 || key > 127)) { e = "This OPLI file holds a drum but does not say for which key."; return false; }
    add(f, drum, drum ? key : 0, v);
    wopl_notes(f, c);
    return true;
}

// TMB, Apogee's timbre bank: 128 instruments and 128 drums of 13 bytes: the eleven, a signed transpose (a drum: the note to play), a signed
// velocity offset. No mark: known by its size and its name's ending. The structure is that of Apogee's published AL_MIDI.C.
bool read_tmb(Bytes d, FmBankFile& f)
{
    size_t vel = 0;
    for (unsigned i = 0; i < 256; ++i) {
        const Bytes p = d + 13 * i;
        const bool drum = i >= 128;
        bool empty = true;
        for (int k = 0; k < 11; ++k) if (p[k]) empty = false;
        if (empty) continue;
        Voice v = from_eleven(p);
        if (drum) v.fixed = p[11] & 127; else v.offa = s8(p[11]);
        v.trim = drum ? kTrimDrum : kTrimMelodic;
        if (p[12]) ++vel;
        add(f, drum, i & 127u, v);
    }
    count_note(f, vel, "is meant to be a little louder or softer than it plays here.", "are meant to be a little louder or softer than they play here.");
    return true;
}

// One sound of Creative's 16 bytes: the eleven; the chip's drum voice (0 = none, 6 to 10 = a drum); a signed transpose; the drum's own MIDI note;
// two that are not used. From the ModdingWiki pages "IBK Format" and "SBI Format". The last five began as filling, so other drum voices or notes
// mean that they are something else: then they are left alone. Which instrument a drum of the chip stands for is not described: it keeps its number.
Voice from_creative(Bytes p, size_t& rhythm)
{
    Voice v = from_eleven(p);
    v.trim = kTrimMelodic;
    const bool drum = p[11] >= 6 && p[11] <= 10;
    if ((p[11] != 0 && !drum) || p[13] > 127) return v;
    if (drum) ++rhythm;
    if (drum && p[13] != 0) v.fixed = p[13]; else v.offa = s8(p[12]);
    return v;
}

// IBK, Creative's instrument bank: "IBK\x1A", 128 x 16 bytes (from_creative), 128 names of 9 bytes. Source: as above.
bool read_ibk(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    const size_t need = 4 + 128 * 16;
    if (n < need) return cut(e, "IBK bank", n, need);
    size_t rhythm = 0;
    for (unsigned i = 0; i < 128; ++i) {
        const Bytes p = d + 4 + 16 * i;
        bool empty = true;
        for (int k = 0; k < 11; ++k) if (p[k]) empty = false;
        if (empty) continue;
        add(f, false, i, from_creative(p, rhythm));
    }
    count_note(f, rhythm, "uses the chip's own drum mode, which is only approximated.", "use the chip's own drum mode, which is only approximated.");
    return true;
}

// SBI, one Sound Blaster instrument: "SBI\x1A" (some files: another fourth byte), a name of 32 bytes, one sound as in an IBK. The five bytes behind
// the eleven can be missing, wholly or in part (ModdingWiki, "SBI Format"): they then count as 0.
bool read_sbi(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    if (n < 36 + 11) return cut(e, "SBI instrument", n, 36 + 11);
    uint8_t p[16] = { 0 };
    std::memcpy(p, d + 36, n - 36 < 16 ? n - 36 : 16);
    size_t rhythm = 0;
    add(f, false, 0, from_creative(p, rhythm));
    count_note(f, rhythm, "uses the chip's own drum mode, which is only approximated.", "");
    return true;
}

// BNK, AdLib's instrument bank: a 28-byte header (version, "ADLIB-", used, total, where the names and the sounds are), names of 12 bytes
// (number of the sound, used, 9 characters), sounds of 30 bytes (kind, drum voice, two operators of 13 values, two waveforms) [MEMORY].
// The sounds have names, not program numbers: the list's order is taken.
Op bnk_op(Bytes p, uint8_t wave)
{
    Op o;
    o.r20 = static_cast<uint8_t>((p[9] ? 0x80 : 0) | (p[10] ? 0x40 : 0) | (p[5] ? 0x20 : 0) | (p[11] ? 0x10 : 0) | (p[1] & 15));
    o.r40 = static_cast<uint8_t>(((p[0] & 3) << 6) | (p[8] & 63));
    o.r60 = static_cast<uint8_t>(((p[3] & 15) << 4) | (p[6] & 15));
    o.r80 = static_cast<uint8_t>(((p[4] & 15) << 4) | (p[7] & 15));
    o.wave = static_cast<uint8_t>(wave & 7);
    return o;
}
bool read_bnk(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    if (n < 28) return cut(e, "BNK bank", n, 28);
    const size_t used = le16(d + 8), total = le16(d + 10), names = le32(d + 12), data = le32(d + 16);
    const size_t list = used < total ? used : total;
    if (list == 0) { e = "This BNK bank holds no sounds."; return false; }
    if (names > n || (n - names) / 12 < list || data > n) { e = "This BNK bank is damaged or cut short: its list of sounds lies outside the file."; return false; }
    size_t bad = 0, rhythm = 0;
    unsigned at = 0;
    for (size_t i = 0; i < list && at < 128; ++i) {
        const Bytes nm = d + names + 12 * i;
        if (nm[2] == 0) continue;                    // a name that is not in use
        const size_t k = le16(nm);
        if ((n - data) / 30 <= k) { ++bad; ++at; continue; }
        const Bytes p = d + data + 30 * k;
        Voice v;
        v.op[0] = bnk_op(p + 2, p[28]);
        v.op[1] = bnk_op(p + 15, p[29]);
        v.c0a = ((p[2 + 2] & 7u) << 1) | (p[2 + 12] ? 0u : 1u);   // AdLib's value: 1 = one operator changes the other, the chip's bit is the opposite
        v.trim = kTrimMelodic;
        if (p[0]) ++rhythm;
        add(f, false, at++, v);
    }
    if (f.tables.programs == 0) { e = "This BNK bank is damaged or cut short: none of its sounds lies inside the file."; return false; }
    count_note(f, bad, "is missing from the file, which seems to be cut short.", "are missing from the file, which seems to be cut short.");
    count_note(f, rhythm, "uses the chip's own drum mode, which is only approximated.", "use the chip's own drum mode, which is only approximated.");
    if (list > 128) f.notes.push_back("The file holds " + num(list) + " sounds. Only the first 128 are used.");
    f.notes.push_back("This kind of file does not say which sound belongs to which instrument number, so they are taken in the file's order.");
    return true;
}

// AD / OPL, the "global timbre library" of the Miles Sound System: a list of (number, bank, 32-bit place) that ends with FF FF, then the sounds: a
// 16-bit length that counts itself, a transpose, then registers 20 40 60 80 E0, C0, 20 40 60 80 E0 (length 14, two operators); length 25 adds
// 20 40 60 80 E0, C0, 20 40 60 80 E0 for two more. Other lengths are the driver's "TV" sound effects. Source: John Miles' own AIL 2.14, which he
// released for any use on 26 May 2000 (XPLAY.C: the list, the first entry found counts; YAMAHA.INC: the rest). There: bank 127 holds the drums by
// key, and a drum's transpose is the note it plays; elsewhere it is signed and added; in a sound of four operators bit 7 of the first C0 is the
// second connection, and of the second C0 nothing is used. No mark of its own: known by its name's ending.
bool read_miles(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    size_t list = 0;
    unsigned bank = 255;                            // the lowest bank of instruments: songs start with bank 0
    while (n - 6 * list >= 2 && d[6 * list + 1] != 255) {
        const Bytes h = d + 6 * list;
        if (h[1] != 127 && h[1] < bank) bank = h[1];
        ++list;
        if (n - 6 * list < 2 || n < 6 * list) { e = "This Miles Sound System bank is damaged or of another kind: its list of sounds has no end."; return false; }
    }
    if (n < 2) return cut(e, "Miles Sound System bank", n, 2);
    size_t bad = 0, effects = 0;
    bool more = false;
    for (size_t i = 0; i < list; ++i) {
        const Bytes h = d + 6 * i;
        const bool drum = h[1] == 127;
        if (!drum && h[1] != bank) { more = true; continue; }
        if (h[0] > 127 || (drum ? f.tables.has_drum : f.tables.has_prog)[h[0]]) continue;
        const size_t at = le32(h + 2);
        const size_t len = at < 6 * list + 2 || at > n || n - at < 2 ? 0 : le16(d + at);
        if (len < 3 || n - at < len) { ++bad; continue; }
        if (len != 14 && len != 25) { ++effects; continue; }
        const Bytes p = d + at + 3;
        Voice v;
        v.nops = len == 25 ? 4 : 2;
        for (int k = 0; k < v.nops; ++k) {
            const Bytes q = p + (k & 1 ? 6 : 0) + (k & 2 ? 11 : 0);
            const Op o = { q[0], q[1], q[2], q[3], q[4] };
            v.op[k] = o;
        }
        v.c0a = p[5] & 15u;
        v.c0b = p[5] >> 7;
        v.flags = 0x60u;                            // YAMAHA.INC, DEF_AV_DEPTH: deep tremolo and vibrato
        if (drum) v.fixed = d[at + 2] & 127; else v.offa = v.offb = s8(d[at + 2]);
        v.trim = drum ? kTrimDrum : kTrimMelodic;
        add(f, drum, h[0], v);
    }
    count_note(f, bad, "is missing from the file, which seems to be damaged or cut short.", "are missing from the file, which seems to be damaged or cut short.");
    count_note(f, effects, "is a sound effect of a kind that cannot be read.", "are sound effects of a kind that cannot be read.");
    if (more) f.notes.push_back("The file holds several banks of instruments. Only the first one is used.");
    return true;
}

// DX7 voices: F0 43 0n 09 20 00, 32 voices of 128 bytes, checksum, F7; or F0 43 0n 00 01 1B, one voice of 155 bytes, checksum, F7. Yamaha's
// layout [MEMORY]; the packed one is what the engine's fm_patch_unpack reads. Several messages in one file follow each other.
void dx7_pack(Bytes u, uint8_t* v)
{
    std::memset(v, 0, 128);
    for (int o = 0; o < 6; ++o) {
        const Bytes s = u + 21 * o;
        uint8_t* t = v + 17 * o;
        for (int k = 0; k < 11; ++k) t[k] = s[k] & 127;             // rates, levels, break point, depths
        t[11] = static_cast<uint8_t>((s[11] & 3) | ((s[12] & 3) << 2));
        t[12] = static_cast<uint8_t>((s[13] & 7) | ((s[20] & 15) << 3));
        t[13] = static_cast<uint8_t>((s[14] & 3) | ((s[15] & 7) << 2));
        t[14] = s[16] & 127;
        t[15] = static_cast<uint8_t>((s[17] & 1) | ((s[18] & 31) << 1));
        t[16] = s[19] & 127;
    }
    for (int k = 0; k < 8; ++k) v[102 + k] = u[126 + k] & 127;      // pitch envelope
    v[110] = u[134] & 31;
    v[111] = static_cast<uint8_t>((u[135] & 7) | ((u[136] & 1) << 3));
    for (int k = 0; k < 4; ++k) v[112 + k] = u[137 + k] & 127;      // LFO speed, delay, depths
    v[116] = static_cast<uint8_t>((u[141] & 1) | ((u[142] & 7) << 1) | ((u[143] & 7) << 4));
    v[117] = u[144] & 127;
    for (int k = 0; k < 10; ++k) v[118 + k] = u[145 + k] & 127;
}
bool read_dx7(Bytes d, size_t n, FmBankFile& f, std::string& e)
{
    size_t at = 0, wrong = 0, more = 0;
    bool short_one = false;
    while (at < n) {
        if (d[at] != 0xF0) { ++at; continue; }
        if (n - at < 6) { short_one = short_one || (n - at >= 2 && d[at + 1] == 0x43); break; }
        const Bytes h = d + at;
        const bool bank = h[1] == 0x43 && h[2] < 16 && h[3] == 9 && h[4] == 0x20 && h[5] == 0;
        const bool one = h[1] == 0x43 && h[2] < 16 && h[3] == 0 && h[4] == 1 && h[5] == 0x1B;
        if (!bank && !one) { ++at; continue; }
        const size_t body = bank ? 4096 : 155;
        if (n - at < 6 + body + 1) { short_one = true; break; }
        unsigned sum = 0;
        bool high = false;
        for (size_t k = 0; k < body; ++k) { sum += h[6 + k]; if (h[6 + k] & 0x80) high = true; }
        if (high) { short_one = true; ++at; continue; }             // a byte that cannot stand inside a message
        if (((sum + h[6 + body]) & 127u) != 0) ++wrong;
        for (size_t k = 0; k < (bank ? 32u : 1u); ++k) {
            if (f.dx7.size() >= 128 * 128) { ++more; continue; }
            f.dx7.resize(f.dx7.size() + 128);
            uint8_t* v = &f.dx7[f.dx7.size() - 128];
            if (bank) std::memcpy(v, h + 6 + 128 * k, 128); else dx7_pack(h + 6, v);
        }
        at += 6 + body + 1;
    }
    if (f.dx7.empty()) {
        e = short_one ? "This DX7 file is damaged or cut short: it holds no complete set of sounds."
                      : "This file holds no DX7 sounds. DX7 files with 32 sounds or with one can be read.";
        return false;
    }
    if (wrong) f.notes.push_back("The file's own check number is wrong. The sounds were read all the same, but some may be damaged.");
    if (short_one) f.notes.push_back("A part of the file is damaged or cut short and was left out.");
    if (more) f.notes.push_back("The file holds more than 128 sounds. Only the first 128 are used.");
    return true;
}

bool ends_with(const std::string& s, const char* end)
{
    const size_t n = std::strlen(end);
    if (s.size() < n) return false;
    for (size_t k = 0; k < n; ++k) {
        char c = s[s.size() - n + k];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        if (c != end[k]) return false;
    }
    return true;
}

}   // namespace

FmBankFile::FmBankFile() { std::memset(&tables, 0, sizeof tables); }

bool fm_bank_file_read(const uint8_t* d, size_t n, const std::string& name, FmBankFile& out, std::string& e)
{
    if (d == nullptr || n == 0) { e = "This file is empty."; return false; }
    if (n > kFmBankFileMax) { e = "This file is too large to be a bank of FM sounds."; return false; }
    FmBankFile f;
    const auto is = [&](size_t at, const char* mark, size_t len) { return n >= at + len && std::memcmp(d + at, mark, len) == 0; };
    bool ok;
    if (is(0, "#OPL_II#", 8)) { f.kind = FmBankKind::Op2; f.format = "Doom OP2 bank"; ok = read_op2(d, n, f, e); }
    else if (is(0, "WOPL3-BANK\0", 11)) { f.kind = FmBankKind::Wopl; f.format = "WOPL bank"; ok = read_wopl(d, n, f, e); }
    else if (is(0, "WOPL3-INST\0", 11)) { f.kind = FmBankKind::Opli; f.format = "OPLI instrument"; ok = read_opli(d, n, f, e); }
    else if (is(0, "WOPN2-", 6)) {
        e = "This is a bank for another FM chip (the Sega Mega Drive's YM2612), which this synth cannot play.";
        return false;
    }
    else if (is(0, "IBK\x1A", 4)) { f.kind = FmBankKind::Ibk; f.format = "Sound Blaster IBK bank"; ok = read_ibk(d, n, f, e); }
    else if (is(0, "SBI", 3)) { f.kind = FmBankKind::Sbi; f.format = "Sound Blaster SBI instrument"; ok = read_sbi(d, n, f, e); }
    else if (is(2, "ADLIB-", 6)) { f.kind = FmBankKind::Bnk; f.format = "AdLib BNK bank"; ok = read_bnk(d, n, f, e); }
    else if (d[0] == 0xF0) { f.kind = FmBankKind::Dx7; f.format = "DX7 sounds"; ok = read_dx7(d, n, f, e); }
    else if (ends_with(name, ".tmb")) {
        if (n != 256 * 13) { e = "This TMB bank is damaged or of another kind: it should be 3328 bytes long, but it is " + num(n) + "."; return false; }
        f.kind = FmBankKind::Tmb; f.format = "Apogee TMB bank"; ok = read_tmb(d, f);
    }
    else if (ends_with(name, ".ad") || ends_with(name, ".opl")) { f.kind = FmBankKind::Miles; f.format = "Miles Sound System bank"; ok = read_miles(d, n, f, e); }
    else { e = "This file is not a bank of FM sounds that can be read, or its beginning is damaged."; return false; }
    if (!ok) return false;
    if (f.kind != FmBankKind::Dx7) {
        if (f.tables.programs + f.tables.drums == 0) { e = "This file holds no sounds."; return false; }
        if (f.tables.programs == 0) f.notes.push_back("The file has no instruments. The default set's instruments play.");
        else if (f.tables.programs < 128) f.notes.push_back("The file has " + num(f.tables.programs) + " of the 128 instruments. The default set plays the others.");
        unsigned gm = 0;                              // the engine plays drum notes 35 to 81
        for (int k = 35; k <= 81; ++k) gm += f.tables.has_drum[k];
        if (gm == 0) f.notes.push_back("The file has no drums. The default set's drums play.");
        else if (gm < 47) f.notes.push_back("The file has " + num(gm) + " of the 47 drums. The default set plays the others.");
    } else {
        const size_t voices = f.dx7.size() / 128;
        f.notes.insert(f.notes.begin(), voices == 1 ? std::string("The file has one voice: program number 1 plays it, and the others play the FM-1 factory DX7 voices.")
            : voices == 128 ? std::string("The file has 128 voices, one for each program number.")
            : "The file has " + num(voices) + " voices: program numbers 1 to " + num(voices) + " play them, and the others play the FM-1 factory DX7 voices.");
    }
    out = f;
    return true;
}

}   // namespace midibn

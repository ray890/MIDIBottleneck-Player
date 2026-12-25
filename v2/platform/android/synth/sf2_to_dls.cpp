// SF2 -> DLS image in memory. See sf2_to_dls.h and sf2/DESIGN.md.
// Every read is checked against the bounds of the chunk it belongs to; any inconsistency fails the whole file (nothing partial).
#include "sf2_to_dls.h"

#include <atomic>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
#include <tuple>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace midibn {
namespace sf2 {
namespace {

// DLS connection numbers (DLS 1 and DLS 2 specifications; the same values as Sonivox's lib_src/dls.h and dls2.h).
enum : uint16_t {
    SRC_NONE = 0x0000, SRC_LFO = 0x0001, SRC_KEYONVELOCITY = 0x0002, SRC_KEYNUMBER = 0x0003, SRC_EG2 = 0x0005, SRC_CHANNELPRESSURE = 0x0008,
    SRC_VIBRATO = 0x0009, SRC_CC1 = 0x0081,
    DST_GAIN = 0x0001, DST_PITCH = 0x0003, DST_PAN = 0x0004, DST_CHORUS = 0x0080, DST_REVERB = 0x0081,
    DST_LFO_FREQUENCY = 0x0104, DST_LFO_STARTDELAY = 0x0105, DST_VIB_FREQUENCY = 0x0114, DST_VIB_STARTDELAY = 0x0115,
    DST_EG1_ATTACKTIME = 0x0206, DST_EG1_DECAYTIME = 0x0207, DST_EG1_RELEASETIME = 0x0209, DST_EG1_SUSTAINLEVEL = 0x020A,
    DST_EG1_DELAYTIME = 0x020B, DST_EG1_HOLDTIME = 0x020C,
    DST_EG2_ATTACKTIME = 0x030A, DST_EG2_DECAYTIME = 0x030B, DST_EG2_RELEASETIME = 0x030D, DST_EG2_SUSTAINLEVEL = 0x030E,
    DST_EG2_DELAYTIME = 0x030F, DST_EG2_HOLDTIME = 0x0310,
    DST_FILTER_CUTOFF = 0x0500, DST_FILTER_Q = 0x0501,
};
const uint32_t kDrumBankFlag = 0x80000000u;   // DLS F_INSTRUMENT_DRUMS
const uint16_t kRgnSelfNonExclusive = 0x0001; // DLS F_RGN_OPTION_SELFNONEXCLUSIVE

inline uint16_t u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t u32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
inline uint32_t fourcc(const char* s) { return u32(reinterpret_cast<const uint8_t*>(s)); }

struct Chunk { uint32_t id = 0; const uint8_t* data = nullptr; uint32_t size = 0; };

// Next chunk inside [p, end). False at the end; `bad` set when a header or size does not fit.
bool next_chunk(const uint8_t*& p, const uint8_t* end, Chunk& c, bool& bad)
{
    if (end - p < 8) { if (end - p > 1) bad = true; return false; }   // one pad byte at the end is tolerated
    c.id = u32(p);
    c.size = u32(p + 4);
    if (c.size > static_cast<size_t>(end - p) - 8) { bad = true; return false; }
    c.data = p + 8;
    const size_t step = 8 + static_cast<size_t>(c.size) + (c.size & 1);
    p = (step >= static_cast<size_t>(end - p)) ? end : p + step;
    return true;
}

// Generator numbers (SF2 2.01 section 8.1.2).
enum Gen {
    G_startAddrsOffset = 0, G_endAddrsOffset = 1, G_startloopAddrsOffset = 2, G_endloopAddrsOffset = 3, G_startAddrsCoarse = 4,
    G_modLfoToPitch = 5, G_vibLfoToPitch = 6, G_modEnvToPitch = 7, G_initialFilterFc = 8, G_initialFilterQ = 9,
    G_modLfoToFilterFc = 10, G_modEnvToFilterFc = 11, G_endAddrsCoarse = 12, G_modLfoToVolume = 13, G_chorusSend = 15,
    G_reverbSend = 16, G_pan = 17, G_delayModLFO = 21, G_freqModLFO = 22, G_delayVibLFO = 23, G_freqVibLFO = 24,
    G_delayModEnv = 25, G_attackModEnv = 26, G_holdModEnv = 27, G_decayModEnv = 28, G_sustainModEnv = 29, G_releaseModEnv = 30,
    G_keynumToModEnvHold = 31, G_keynumToModEnvDecay = 32, G_delayVolEnv = 33, G_attackVolEnv = 34, G_holdVolEnv = 35,
    G_decayVolEnv = 36, G_sustainVolEnv = 37, G_releaseVolEnv = 38, G_keynumToVolEnvHold = 39, G_keynumToVolEnvDecay = 40,
    G_instrument = 41, G_keyRange = 43, G_velRange = 44, G_startloopAddrsCoarse = 45, G_keynum = 46, G_velocity = 47,
    G_initialAttenuation = 48, G_endloopAddrsCoarse = 50, G_coarseTune = 51, G_fineTune = 52, G_sampleID = 53,
    G_sampleModes = 54, G_scaleTuning = 56, G_exclusiveClass = 57, G_overridingRootKey = 58, G_count = 61
};

int default_gen(int g)
{
    switch (g) {
    case G_initialFilterFc: return 13500;
    case G_delayModLFO: case G_delayVibLFO: case G_delayModEnv: case G_attackModEnv: case G_holdModEnv: case G_decayModEnv:
    case G_releaseModEnv: case G_delayVolEnv: case G_attackVolEnv: case G_holdVolEnv: case G_decayVolEnv: case G_releaseVolEnv:
        return -12000;
    case G_scaleTuning: return 100;
    case G_overridingRootKey: case G_keynum: case G_velocity: return -1;
    default: return 0;
    }
}

// Generators a preset zone may not set (SF2 2.01 section 8.5): sample offsets, keynum, velocity, sample modes, exclusive class, root key.
bool preset_may_add(int g)
{
    switch (g) {
    case G_startAddrsOffset: case G_endAddrsOffset: case G_startloopAddrsOffset: case G_endloopAddrsOffset: case G_startAddrsCoarse:
    case G_endAddrsCoarse: case G_startloopAddrsCoarse: case G_endloopAddrsCoarse: case G_keynum: case G_velocity:
    case G_sampleModes: case G_exclusiveClass: case G_overridingRootKey: case G_instrument: case G_sampleID:
    case G_keyRange: case G_velRange:
        return false;
    default: return true;
    }
}

struct Zone {
    bool set[G_count] = {};
    int val[G_count] = {};
    int key_lo = 0, key_hi = 127, vel_lo = 0, vel_hi = 127;
    int link = -1;                     // instrument (preset zone) or sample (instrument zone)
    // whether the zone writes its own key / velocity range. A zone's own range replaces the global zone's even when it
    // is the full 0-127 (SF2 2.01 section 7.3: a local generator supersedes the global one); before, an explicit 0-127 was taken
    // as "not set" and a narrower global range was used instead, silencing the rest of the keyboard.
    bool key_set = false, vel_set = false;
    // the private selection generators (sf2_to_dls.h kGenMbSeqLength ... kGenMbRandHigh), unsigned.
    uint32_t sel_set = 0;
    int sel[5] = {};   // [4] = kGenMbTrigger
    // modulators Sonivox's DLS connections can play (route table below): base = added to the destination generator,
    // slope = added at full source (velocity, key or controller 127).
    bool mset[12] = {};
    int mbase[12] = {}, mslope[12] = {};
};

// SF2 modulator routes Sonivox has a DLS connection for (eas_mdls.c connTable). A linear unipolar source x in 0..1
// (negative direction: 1 - x) times the amount; concave and convex sources are played as linear (an approximation).
enum Route { M_VEL_FC, M_KEY_FC, M_VEL_ATK_VOL, M_VEL_ATK_MOD, M_CC1_VIB, M_PRS_VIB, M_CC1_LFO_PITCH, M_PRS_LFO_PITCH,
             M_CC1_LFO_FC, M_PRS_LFO_FC, M_CC1_LFO_VOL, M_PRS_LFO_VOL, M_ROUTES };
// SF2 2.01 section 8.4 default modulators that land on a route: velocity -> filter cutoff -2400 cents (negative, so soft notes
// are darker: base -2400, +2400 at velocity 127), mod wheel and channel pressure -> vibrato 50 cents. The others (velocity ->
// attenuation, CC7, CC10, CC11, CC91, CC93, pitch wheel) are Sonivox's own channel handling or the velocity connection below.
// The velocity -> cutoff default is OFF for now (judgement, to be decided by the lead/user): it turns Sonivox's filter
// on for every voice, which measured 1.8x the mixing time (dense.mid 10 s + full.sf2, best of 5: 0.129 s against 0.070 s) and
// lowered a 441 Hz sine far below the cutoff by 4.4 dB (peak 26486 -> 15988), a passband loss of Sonivox's original filter
// (suspected, not proven). Soundfonts that declare their own velocity -> cutoff modulator still get it.
// (12-17): kept OFF after measuring it with the float filter (now the default): the sound is right there (a loud
// note and the 441 Hz sine bit-identical to the rule off, a soft noise note darker), but every soft note (below velocity 74)
// gets a filter: dense.mid + full.sf2 mixing 0.061-0.075 s off -> 0.118-0.127 s on, all-soft variant 0.064 -> 0.26-0.32 s.
// Not compared with BASSMIDI yet (MODULATORS-COMPARISON.md).
constexpr bool kDefaultVelocityToFilter = false;
int default_base(int m) { return (m == M_VEL_FC && kDefaultVelocityToFilter) ? -2400 : 0; }
int default_slope(int m) { return (m == M_VEL_FC && kDefaultVelocityToFilter) ? 2400 : (m == M_CC1_VIB || m == M_PRS_VIB) ? 50 : 0; }
// Sonivox adds (source * value) >> 7 with the source 0..127 (eas_dlssynth.c 194-198, 267-285, 524): value for a slope at 127.
int per128(int slope) { return (slope * 128 + (slope >= 0 ? 63 : -63)) / 127; }

struct Sf2 {
    uint64_t smpl_at = 0; uint32_t smpl_frames = 0;   // where the samples start in the source (they are not held)
    std::vector<uint8_t> pdta_bytes;                   // the preset section, read whole (the pointers below point into it)
    const uint8_t *phdr = nullptr, *pbag = nullptr, *pmod = nullptr, *pgen = nullptr, *inst = nullptr, *ibag = nullptr,
                  *imod = nullptr, *igen = nullptr, *shdr = nullptr;
    uint32_t n_phdr = 0, n_pbag = 0, n_pmod = 0, n_pgen = 0, n_inst = 0, n_ibag = 0, n_imod = 0, n_igen = 0, n_shdr = 0;
};

// Reads one bag's generators and modulators into z. `inst_level` selects the link generator (sampleID vs instrument).
bool read_zone(const uint8_t* bag, uint32_t n_bag, uint32_t b, const uint8_t* gen, uint32_t n_gen, const uint8_t* mod, uint32_t n_mod,
               bool inst_level, Zone& z, ConvertStats& st, std::string& error)
{
    if (b + 1 >= n_bag) { error = "The file's zone list is damaged."; return false; }
    const uint32_t g0 = u16(bag + 4 * b), g1 = u16(bag + 4 * (b + 1));
    const uint32_t m0 = u16(bag + 4 * b + 2), m1 = u16(bag + 4 * (b + 1) + 2);
    if (g0 > g1 || g1 > n_gen || m0 > m1 || m1 > n_mod) { error = "The file's generator or modulator lists are damaged."; return false; }
    st.zone_work += 16 + (g1 - g0) + 16 * static_cast<uint64_t>(m1 - m0);
    if (st.zone_work > st.zone_work_limit) { error = kTooMuchWork; return false; }   //
    for (uint32_t i = g0; i < g1; ++i) {
        const uint8_t* r = gen + 4 * i;
        const int op = u16(r);
        if (op == G_keyRange) { z.key_set = true; z.key_lo = std::min<int>(r[2], 127); z.key_hi = std::min<int>(r[3], 127); continue; }
        if (op == G_velRange) { z.vel_set = true; z.vel_lo = std::min<int>(r[2], 127); z.vel_hi = std::min<int>(r[3], 127); continue; }
        if (op >= kGenMbSeqLength && op <= kGenMbTrigger) { z.sel_set |= 1u << (op - kGenMbSeqLength); z.sel[op - kGenMbSeqLength] = u16(r + 2); continue; }
        const int amount = static_cast<int16_t>(u16(r + 2));
        if (op == (inst_level ? G_sampleID : G_instrument)) { z.link = u16(r + 2); break; }   // the link ends the zone (spec)
        if (op >= 0 && op < G_count) { z.set[op] = true; z.val[op] = amount; }
    }
    for (uint32_t i = m0; i < m1; ++i) {
        const uint8_t* r = mod + 10 * i;
        const uint16_t src = u16(r), dst = u16(r + 2), amt_src = u16(r + 6), trans = u16(r + 8);
        const int amount = static_cast<int16_t>(u16(r + 4));
        if (src == 0 && dst == 0 && amount == 0) continue;   // terminal or empty record
        // Kept: a unipolar linear (or concave/convex, played as linear) velocity, key number, mod wheel or channel pressure source,
        // no second source, linear transform, to a destination in the route table. Source operand bits: index 0-6, CC 7,
        // direction 8 (1 = negative), polarity 9 (1 = bipolar), type 10-15 (SF2 2.01 section 8.2.1).
        const int idx = src & 0x7F, type = src >> 10;
        const bool cc = (src & 0x80) != 0, neg = (src & 0x100) != 0, bip = (src & 0x200) != 0;
        int m = -1;
        if (amt_src == 0 && trans == 0 && !bip && type <= 2) {
            if (!cc && idx == 2)
                m = dst == G_initialFilterFc ? M_VEL_FC : dst == G_attackVolEnv ? M_VEL_ATK_VOL : dst == G_attackModEnv ? M_VEL_ATK_MOD : -1;
            else if (!cc && idx == 3)
                m = dst == G_initialFilterFc ? M_KEY_FC : -1;
            else if ((cc && idx == 1) || (!cc && idx == 13)) {
                const int o = cc ? 0 : 1;   // mod wheel, channel pressure
                m = dst == G_vibLfoToPitch ? M_CC1_VIB + o : dst == G_modLfoToPitch ? M_CC1_LFO_PITCH + o
                  : dst == G_modLfoToFilterFc ? M_CC1_LFO_FC + o : dst == G_modLfoToVolume ? M_CC1_LFO_VOL + o : -1;
            }
        }
        if (m < 0) { st.modulators_ignored++; continue; }
        z.mset[m] = true; z.mbase[m] = neg ? amount : 0; z.mslope[m] = neg ? -amount : amount;
    }
    return true;
}

struct Region {
    int key_lo, key_hi, vel_lo, vel_hi, key_group, unity, fine, atten_cb, wave;
    uint32_t loop_start, loop_len;
    std::vector<uint8_t> art;   // the art2 chunk's connections
    // round robin / random selection for the "mbsz" chunk; written only when sel is true.
    bool sel = false;
    int seq_len = 0, seq_pos = 0, rand_lo = 0, rand_hi = 65535;
    int trigger = 0;   // 1 release, 2 release_key
};
struct Wave { uint32_t start, end, rate, loop_start, loop_len; };
size_t strnlen_(const char* s, size_t n) { size_t i = 0; while (i < n && s[i]) ++i; return i; }

struct Inst { uint32_t bank, program; std::vector<Region> regions; std::string name; };

// the instruments that fit `budget` bytes. Estimated image bytes: the samples (shared samples once) plus the headers
// (generous per-region, per-wave and per-instrument figures, so the real image is never larger than the estimate). Order of
// priority: the standard drum kit, the 128 standard instruments (bank 0), other drum kits, then the variation banks by bank and
// program. An instrument that does not fit is left out and the next, smaller ones are still tried. Nothing changes (nothing is
// removed, nothing renumbered) when everything fits.
bool select_partial(std::vector<Inst>& insts, std::vector<Wave>& waves, uint32_t& total_regions, uint64_t budget, ConvertStats& st,
                    std::string& error)
{
    const uint64_t cap = std::min<uint64_t>(budget, kMaxImageBytes);
    const uint64_t kFixed = 8192, kPerInst = 160, kPerRegion = 240, kPerWave = 160;
    auto wave_bytes = [&](size_t w) { return 2 * static_cast<uint64_t>(waves[w].end - waves[w].start); };
    uint64_t all = kFixed;
    for (size_t w = 0; w < waves.size(); ++w) all += wave_bytes(w) + kPerWave;
    uint64_t regions = 0;
    for (const Inst& in : insts) {
        all += kPerInst;
        for (const Region& r : in.regions) { all += kPerRegion + r.art.size(); ++regions; }
    }
    if (all <= cap && insts.size() <= kMaxInstruments && regions <= kMaxRegions && waves.size() <= kMaxWaves) return true;

    std::vector<size_t> order(insts.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto key = [&](size_t i) {
        const Inst& in = insts[i];
        const bool drum = in.bank == kDrumBankFlag;
        const uint32_t cls = drum && in.program == 0 ? 0 : (!drum && in.bank == 0) ? 1 : drum ? 2 : 3;
        return std::make_tuple(cls, in.bank, in.program, i);
    };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return key(a) < key(b); });

    std::vector<char> wave_in(waves.size(), 0), keep(insts.size(), 0), mark(waves.size(), 0);
    uint64_t used = kFixed, n_regions = 0, n_waves = 0, n_insts = 0, smallest = 0;
    for (size_t i : order) {
        const Inst& in = insts[i];
        std::vector<size_t> fresh;
        uint64_t cost = kPerInst;
        for (const Region& r : in.regions) {
            cost += kPerRegion + r.art.size();
            const size_t w = static_cast<size_t>(r.wave);
            if (!wave_in[w] && !mark[w]) { mark[w] = 1; fresh.push_back(w); cost += wave_bytes(w) + kPerWave; }
        }
        for (size_t w : fresh) mark[w] = 0;
        if (smallest == 0 || cost < smallest) smallest = cost;
        if (used + cost > cap || n_insts + 1 > kMaxInstruments || n_regions + in.regions.size() > kMaxRegions || n_waves + fresh.size() > kMaxWaves)
            continue;
        used += cost; n_regions += in.regions.size(); n_waves += fresh.size(); ++n_insts; keep[i] = 1;
        for (size_t w : fresh) wave_in[w] = 1;
    }
    if (n_insts == 0) {
        char b[160];
        std::snprintf(b, sizeof(b), "There is not enough free memory to load this sound bank (even its smallest instrument needs about %llu MB).",
                      static_cast<unsigned long long>((smallest + 1048575) >> 20));
        error = b;
        return false;
    }
    std::vector<int> remap(waves.size(), -1);
    std::vector<Wave> nw;
    for (size_t w = 0; w < waves.size(); ++w)
        if (wave_in[w]) { remap[w] = static_cast<int>(nw.size()); nw.push_back(waves[w]); }
    std::vector<Inst> kept;
    for (size_t i = 0; i < insts.size(); ++i) {
        if (!keep[i]) {
            std::string n = insts[i].name.empty() ? ("bank " + std::to_string(insts[i].bank >> 8) + " program " + std::to_string(insts[i].program)) : insts[i].name;
            if (insts[i].bank == kDrumBankFlag) n += " (drum kit)";
            st.left_out.push_back(n);
            continue;
        }
        for (Region& r : insts[i].regions) r.wave = remap[r.wave];
        kept.push_back(std::move(insts[i]));
    }
    insts.swap(kept);
    waves.swap(nw);
    total_regions = static_cast<uint32_t>(n_regions);
    return true;
}


// the head bytes are held in b; sample bytes are only recorded (samples()), so positions in the image are b
// indexes plus the sample bytes recorded before them.
class Writer {
public:
    std::vector<uint8_t> b;
    std::vector<DlsImage::Piece> pieces;
    uint64_t skipped = 0;
    void put16(uint32_t v) { b.push_back(v & 0xff); b.push_back((v >> 8) & 0xff); }
    void put32(uint32_t v) { put16(v & 0xffff); put16(v >> 16); }
    void id(const char* s) { b.insert(b.end(), s, s + 4); }
    uint64_t vend() const { return b.size() + skipped; }
    uint64_t vpos(size_t i) const   // image position of head byte i
    {
        auto it = std::upper_bound(pieces.begin(), pieces.end(), static_cast<uint64_t>(i),
                                   [](uint64_t v, const DlsImage::Piece& p) { return v < p.head_at; });
        if (it == pieces.begin()) return i;
        --it;
        return i + (it->image_at - it->head_at + it->bytes);
    }
    void samples(uint64_t source_at, uint32_t bytes) { pieces.push_back({vend(), b.size(), source_at, bytes}); skipped += bytes; }
    size_t open(const char* ck, const char* list_type = nullptr)
    {
        id(ck); const size_t at = b.size(); put32(0);
        if (list_type) id(list_type);
        return at;
    }
    void close(size_t at)
    {
        const uint32_t size = static_cast<uint32_t>(vend() - vpos(at) - 4);
        for (int i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(size >> (8 * i));
        if (size & 1) b.push_back(0);
    }
};

void conn(std::vector<uint8_t>& a, uint16_t src, uint16_t ctl, uint16_t dst, int value)
{
    value = std::max(-32768, std::min(32767, value));
    const uint32_t scale = static_cast<uint32_t>(value) << 16;
    const uint16_t f[4] = {src, ctl, dst, 0};
    uint8_t b[12];
    for (int i = 0; i < 4; ++i) { b[2 * i] = static_cast<uint8_t>(f[i] & 0xff); b[2 * i + 1] = static_cast<uint8_t>(f[i] >> 8); }
    for (int i = 0; i < 4; ++i) b[8 + i] = static_cast<uint8_t>(scale >> (8 * i));
    a.insert(a.end(), b, b + 12);
}

int clampi(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }
int tc(int v) { return clampi(v, -12000, 8000); }   // SF2 time cents range
int delay_tc(int v) { return v <= -12000 ? -32768 : tc(v); }   // -32768 = Sonivox's "no delay"

void build_art(const int* g, const int* mb, const int* ms, std::vector<uint8_t>& a)
{
    a.reserve(480);   // 40 connections
    // Velocity: Sonivox makes a DLS sound velocity-sensitive only when this connection is non-zero (eas_mdls.c Convert_art,
    // FLAG_DLS_VELOCITY_SENSITIVE), and then scales by (velocity/127)^2 (eas_dlssynth.c), which is SF2's default
    // velocity-to-attenuation modulator (960 cB, concave) closely enough. Without it every note would play at full volume.
    conn(a, SRC_KEYONVELOCITY, SRC_NONE, DST_GAIN, -960);
    // Volume envelope (EG1). SF2 key-number scaling: time = base + (60 - key) * k timecents (unchanged at key 60, shorter for
    // higher keys when k > 0). Sonivox: time = base' + (value * key) >> 7 (eas_dlssynth.c). So base' = base + 60k, value = -128k.
    // value is 16-bit, so k is limited to +-255 timecents per key (SF2 allows +-1200; real soundfonts stay far below).
    const int kvh = clampi(g[G_keynumToVolEnvHold], -255, 255), kvd = clampi(g[G_keynumToVolEnvDecay], -255, 255);
    const int kmh = clampi(g[G_keynumToModEnvHold], -255, 255), kmd = clampi(g[G_keynumToModEnvDecay], -255, 255);
    conn(a, SRC_NONE, SRC_NONE, DST_EG1_DELAYTIME, delay_tc(g[G_delayVolEnv]));
    conn(a, SRC_NONE, SRC_NONE, DST_EG1_ATTACKTIME, tc(g[G_attackVolEnv] + mb[M_VEL_ATK_VOL]));
    if (ms[M_VEL_ATK_VOL]) conn(a, SRC_KEYONVELOCITY, SRC_NONE, DST_EG1_ATTACKTIME, per128(clampi(ms[M_VEL_ATK_VOL], -12000, 12000)));
    // the SF2 range applies to the font's own time (clamped first); the 60k offset is added after, so the time at
    // key 60 stays the font's. Before, base + 60k was clamped to 8000, so a long decay with key scaling faded far too fast
    // (Setzer's SPC piano: 4506 + 60 * 117 cut to 8000, so 980 timecents (1.8 s) at key 60 instead of 4506 (13.5 s)).
    // The sum fits Sonivox's 16-bit field: at most 8000 + 60 * 255 = 23300.
    conn(a, SRC_NONE, SRC_NONE, DST_EG1_HOLDTIME, tc(g[G_holdVolEnv]) + 60 * kvh);
    conn(a, SRC_NONE, SRC_NONE, DST_EG1_DECAYTIME, tc(g[G_decayVolEnv]) + 60 * kvd);
    conn(a, SRC_KEYNUMBER, SRC_NONE, DST_EG1_HOLDTIME, -128 * kvh);
    conn(a, SRC_KEYNUMBER, SRC_NONE, DST_EG1_DECAYTIME, -128 * kvd);
    // Sonivox's EG1 is applied in decibels over 96 dB (eas_dlssynth.c), so attenuation in cB maps linearly to the 0.1 % level.
    conn(a, SRC_NONE, SRC_NONE, DST_EG1_SUSTAINLEVEL, 1000 - (1000 * clampi(g[G_sustainVolEnv], 0, 960)) / 960);
    conn(a, SRC_NONE, SRC_NONE, DST_EG1_RELEASETIME, tc(g[G_releaseVolEnv]));
    // Modulation envelope (EG2).
    conn(a, SRC_NONE, SRC_NONE, DST_EG2_DELAYTIME, delay_tc(g[G_delayModEnv]));
    conn(a, SRC_NONE, SRC_NONE, DST_EG2_ATTACKTIME, tc(g[G_attackModEnv] + mb[M_VEL_ATK_MOD]));
    if (ms[M_VEL_ATK_MOD]) conn(a, SRC_KEYONVELOCITY, SRC_NONE, DST_EG2_ATTACKTIME, per128(clampi(ms[M_VEL_ATK_MOD], -12000, 12000)));
    conn(a, SRC_NONE, SRC_NONE, DST_EG2_HOLDTIME, tc(g[G_holdModEnv]) + 60 * kmh);   // as for EG1 above
    conn(a, SRC_NONE, SRC_NONE, DST_EG2_DECAYTIME, tc(g[G_decayModEnv]) + 60 * kmd);
    conn(a, SRC_KEYNUMBER, SRC_NONE, DST_EG2_HOLDTIME, -128 * kmh);
    conn(a, SRC_KEYNUMBER, SRC_NONE, DST_EG2_DECAYTIME, -128 * kmd);
    conn(a, SRC_NONE, SRC_NONE, DST_EG2_SUSTAINLEVEL, 1000 - clampi(g[G_sustainModEnv], 0, 1000));
    conn(a, SRC_NONE, SRC_NONE, DST_EG2_RELEASETIME, tc(g[G_releaseModEnv]));
    conn(a, SRC_EG2, SRC_NONE, DST_PITCH, clampi(g[G_modEnvToPitch], -12000, 12000));
    // LFOs: SF2 and DLS both give frequency in absolute cents from 8.176 Hz.
    conn(a, SRC_NONE, SRC_NONE, DST_LFO_FREQUENCY, clampi(g[G_freqModLFO], -16000, 4500));
    conn(a, SRC_NONE, SRC_NONE, DST_LFO_STARTDELAY, delay_tc(g[G_delayModLFO]));
    conn(a, SRC_NONE, SRC_NONE, DST_VIB_FREQUENCY, clampi(g[G_freqVibLFO], -16000, 4500));
    conn(a, SRC_NONE, SRC_NONE, DST_VIB_STARTDELAY, delay_tc(g[G_delayVibLFO]));
    // LFO depths: the generator plus a modulator's base (negative-direction sources), and the mod wheel / channel pressure parts
    // (Sonivox: depth + (controller * value) >> 7). SF2's defaults add 50 cents of vibrato for each of the two controllers.
    conn(a, SRC_LFO, SRC_NONE, DST_PITCH, clampi(g[G_modLfoToPitch] + mb[M_CC1_LFO_PITCH] + mb[M_PRS_LFO_PITCH], -12000, 12000));
    conn(a, SRC_VIBRATO, SRC_NONE, DST_PITCH, clampi(g[G_vibLfoToPitch] + mb[M_CC1_VIB] + mb[M_PRS_VIB], -12000, 12000));
    conn(a, SRC_LFO, SRC_NONE, DST_GAIN, clampi(g[G_modLfoToVolume] + mb[M_CC1_LFO_VOL] + mb[M_PRS_LFO_VOL], -960, 960));
    conn(a, SRC_VIBRATO, SRC_CC1, DST_PITCH, per128(clampi(ms[M_CC1_VIB], -12000, 12000)));
    conn(a, SRC_VIBRATO, SRC_CHANNELPRESSURE, DST_PITCH, per128(clampi(ms[M_PRS_VIB], -12000, 12000)));
    if (ms[M_CC1_LFO_PITCH]) conn(a, SRC_LFO, SRC_CC1, DST_PITCH, per128(clampi(ms[M_CC1_LFO_PITCH], -12000, 12000)));
    if (ms[M_PRS_LFO_PITCH]) conn(a, SRC_LFO, SRC_CHANNELPRESSURE, DST_PITCH, per128(clampi(ms[M_PRS_LFO_PITCH], -12000, 12000)));
    if (ms[M_CC1_LFO_VOL]) conn(a, SRC_LFO, SRC_CC1, DST_GAIN, per128(clampi(ms[M_CC1_LFO_VOL], -960, 960)));
    if (ms[M_PRS_LFO_VOL]) conn(a, SRC_LFO, SRC_CHANNELPRESSURE, DST_GAIN, per128(clampi(ms[M_PRS_LFO_VOL], -960, 960)));
    // Filter: left off (Sonivox's default, no filter work) only when fully open and nothing moves it. SF2's default
    // velocity -> cutoff modulator moves it, so a soundfont gets the filter on every voice unless it sets that modulator to 0.
    // The base may go below SF2's 1500-cent minimum because the velocity part adds up to 2400 back; Sonivox clamps the
    // resulting cutoff itself (eas_dlssynth.c 291-294).
    const int fc_gen = clampi(g[G_initialFilterFc], 1500, 13500);
    const int fc = clampi(fc_gen + mb[M_VEL_FC] + mb[M_KEY_FC], -12000, 13500);
    const int lfo_fc = clampi(g[G_modLfoToFilterFc] + mb[M_CC1_LFO_FC] + mb[M_PRS_LFO_FC], -12000, 12000);
    if (fc < 13500 || lfo_fc != 0 || g[G_modEnvToFilterFc] != 0 || ms[M_VEL_FC] || ms[M_KEY_FC] || ms[M_CC1_LFO_FC] || ms[M_PRS_LFO_FC]) {
        conn(a, SRC_NONE, SRC_NONE, DST_FILTER_CUTOFF, fc);
        conn(a, SRC_NONE, SRC_NONE, DST_FILTER_Q, clampi(g[G_initialFilterQ], 0, 960));
        conn(a, SRC_LFO, SRC_NONE, DST_FILTER_CUTOFF, lfo_fc);
        conn(a, SRC_EG2, SRC_NONE, DST_FILTER_CUTOFF, clampi(g[G_modEnvToFilterFc], -12000, 12000));
        if (ms[M_VEL_FC]) conn(a, SRC_KEYONVELOCITY, SRC_NONE, DST_FILTER_CUTOFF, per128(clampi(ms[M_VEL_FC], -12000, 12000)));
        if (ms[M_KEY_FC]) conn(a, SRC_KEYNUMBER, SRC_NONE, DST_FILTER_CUTOFF, per128(clampi(ms[M_KEY_FC], -12000, 12000)));
        if (ms[M_CC1_LFO_FC]) conn(a, SRC_LFO, SRC_CC1, DST_FILTER_CUTOFF, per128(clampi(ms[M_CC1_LFO_FC], -12000, 12000)));
        if (ms[M_PRS_LFO_FC]) conn(a, SRC_LFO, SRC_CHANNELPRESSURE, DST_FILTER_CUTOFF, per128(clampi(ms[M_PRS_LFO_FC], -12000, 12000)));
    }
    conn(a, SRC_NONE, SRC_NONE, DST_PAN, clampi(g[G_pan], -500, 500));
    conn(a, SRC_NONE, SRC_NONE, DST_REVERB, clampi(g[G_reverbSend], 0, 1000));
    conn(a, SRC_NONE, SRC_NONE, DST_CHORUS, clampi(g[G_chorusSend], 0, 1000));   // Sonivox has no chorus; kept for completeness
    // scaleTuning (cents per key) as DLS key-number-to-pitch over 128 keys.
    // Sonivox: pitch += (keyNumToPitch * key) >> 7 (eas_dlssynth.c), so 100 cents per key = 12800; 16-bit, so at most 255 per key.
    conn(a, SRC_KEYNUMBER, SRC_NONE, DST_PITCH, 128 * clampi(g[G_scaleTuning], 0, 255));
}

// next_chunk over a source read by position (the same rules: a header or size that does not fit sets `bad`).
struct ChunkAt { uint32_t id = 0, size = 0; uint64_t at = 0; };
bool next_chunk_at(const ReadAtFn& rd, uint64_t& p, uint64_t end, ChunkAt& c, bool& bad)
{
    if (end - p < 8) { if (end - p > 1) bad = true; return false; }
    uint8_t h[8];
    if (!rd(p, h, 8)) { bad = true; return false; }
    c.id = u32(h);
    c.size = u32(h + 4);
    if (c.size > end - p - 8) { bad = true; return false; }
    c.at = p + 8;
    const uint64_t step = 8 + static_cast<uint64_t>(c.size) + (c.size & 1);
    p = (step >= end - p) ? end : p + step;
    return true;
}

// finds the samples (position only) and reads the preset section; the samples are never read here.
bool parse(const ReadAtFn& rd, uint64_t length, Sf2& f, std::string& error)
{
    uint8_t h[12];
    if (length < 12 || !rd(0, h, 12) || !is_sf2(h, 12)) { error = "This is not an SF2 soundfont."; return false; }
    const uint64_t end = std::min<uint64_t>(length, 8 + static_cast<uint64_t>(u32(h + 4)));
    uint64_t p = 12;
    ChunkAt c; bool bad = false;
    bool have_sdta = false, have_pdta = false;
    uint64_t sdta = 0, pdta = 0; uint32_t sdta_size = 0, pdta_size = 0;
    while (next_chunk_at(rd, p, end, c, bad)) {
        if (c.id != fourcc("LIST") || c.size < 4) continue;
        uint8_t t[4];
        if (!rd(c.at, t, 4)) { bad = true; break; }
        if (u32(t) == fourcc("sdta")) { sdta = c.at + 4; sdta_size = c.size - 4; have_sdta = true; }
        if (u32(t) == fourcc("pdta")) { pdta = c.at + 4; pdta_size = c.size - 4; have_pdta = true; }
    }
    if (bad || !have_sdta || !have_pdta) { error = "The SF2 file is damaged or incomplete (its sample or preset section is missing)."; return false; }
    p = sdta;
    bool have_smpl = false;
    while (next_chunk_at(rd, p, sdta + sdta_size, c, bad))
        if (c.id == fourcc("smpl")) { f.smpl_at = c.at; f.smpl_frames = c.size / 2; have_smpl = true; }
    if (bad || !have_smpl) { error = "The SF2 file has no sample data."; return false; }
    f.pdta_bytes.resize(pdta_size);
    if (pdta_size && !rd(pdta, f.pdta_bytes.data(), pdta_size)) { error = "The SF2 file could not be read completely."; return false; }
    const uint8_t* pd = f.pdta_bytes.data();
    Chunk ck;
    struct Want { const char* id; uint32_t rec; const uint8_t** ptr; uint32_t* n; } want[] = {
        {"phdr", 38, &f.phdr, &f.n_phdr}, {"pbag", 4, &f.pbag, &f.n_pbag}, {"pmod", 10, &f.pmod, &f.n_pmod},
        {"pgen", 4, &f.pgen, &f.n_pgen}, {"inst", 22, &f.inst, &f.n_inst}, {"ibag", 4, &f.ibag, &f.n_ibag},
        {"imod", 10, &f.imod, &f.n_imod}, {"igen", 4, &f.igen, &f.n_igen}, {"shdr", 46, &f.shdr, &f.n_shdr}};
    const uint8_t* q = pd;
    while (next_chunk(q, pd + pdta_size, ck, bad))
        for (auto& w : want)
            if (ck.id == fourcc(w.id)) {
                if (ck.size % w.rec != 0) { error = std::string("The SF2 file's ") + w.id + " list has a wrong size."; return false; }
                *w.ptr = ck.data; *w.n = ck.size / w.rec;
            }
    if (bad) { error = "The SF2 file's preset section is damaged."; return false; }
    for (auto& w : want)
        if (!*w.ptr || *w.n < 1) { error = std::string("The SF2 file's ") + w.id + " list is missing."; return false; }
    if (f.n_phdr < 2 || f.n_inst < 2 || f.n_shdr < 2) { error = "The SF2 file contains no presets, instruments or samples."; return false; }
    return true;
}

} // namespace

std::string partial_notice(const ConvertStats& st, const std::string& name)
{
    if (st.left_out.empty()) return std::string();
    std::string t = "Loaded " + std::to_string(st.presets) + " of " + std::to_string(st.presets_total) + " instruments" +
                    (name.empty() ? std::string() : " of " + name) + ", because the whole soundfont does not fit in the memory free now " +
                    "(the standard instruments and the standard drum kit were loaded first). Left out: ";
    const size_t shown = std::min<size_t>(st.left_out.size(), 8);
    for (size_t i = 0; i < shown; ++i) t += (i ? ", " : "") + st.left_out[i];
    if (st.left_out.size() > shown) t += " and " + std::to_string(st.left_out.size() - shown) + " more";
    return t + ".";
}

namespace { std::atomic<AvailableMemoryFn> g_available_for_tests(nullptr); }
void set_available_memory_for_tests(AvailableMemoryFn fn) { g_available_for_tests.store(fn); }

uint64_t available_memory()
{
    if (const AvailableMemoryFn fn = g_available_for_tests.load()) return fn();
    uint64_t avail = 0;   // bytes this process can still take
#ifdef _WIN32
    // GlobalMemoryStatusEx exists from Windows 2000 (not on 95/98/Me): looked up by name; GlobalMemoryStatus (every Windows) otherwise.
    typedef struct { DWORD len, load; ULONGLONG phys, availPhys, page, availPage, virt, availVirt, availExt; } MsEx;
    typedef BOOL (WINAPI *ExFn)(MsEx*);
    const HMODULE k = GetModuleHandleA("kernel32.dll");
    const ExFn ex = k ? reinterpret_cast<ExFn>(reinterpret_cast<void*>(GetProcAddress(k, "GlobalMemoryStatusEx"))) : nullptr;
    MsEx m; std::memset(&m, 0, sizeof(m)); m.len = sizeof(m);
    if (ex && ex(&m)) {
        avail = std::min<uint64_t>(m.availVirt, m.availPage);
    } else {
        MEMORYSTATUS o; std::memset(&o, 0, sizeof(o)); o.dwLength = sizeof(o);
        GlobalMemoryStatus(&o);
        if (o.dwAvailVirtual == 0) return 0;   // unknown
        avail = std::min<uint64_t>(o.dwAvailVirtual, o.dwAvailPageFile);
    }
#elif defined(__linux__)
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[160]; unsigned long long kb;
        while (std::fgets(line, sizeof(line), f))
            if (std::sscanf(line, "MemAvailable: %llu kB", &kb) == 1) { avail = kb * 1024ull; break; }
        std::fclose(f);
    }
    if (avail == 0) {
        const long pages = sysconf(_SC_AVPHYS_PAGES), size = sysconf(_SC_PAGESIZE);
        if (pages > 0 && size > 0) avail = static_cast<uint64_t>(pages) * static_cast<uint64_t>(size);
    }
    if (sizeof(void*) == 4) avail = std::min<uint64_t>(avail, 1536ull << 20);   // a 32-bit process: address space is the limit, not memory
#endif
    return avail;
}

uint64_t available_sound_budget()
{
    const uint64_t avail = available_memory();
    if (avail == 0) return 0;
    const uint64_t margin = std::max<uint64_t>(128ull << 20, avail / 4);
    const uint64_t budget = avail > margin ? avail - margin : 1;
    return std::min<uint64_t>(budget, kMaxImageBytes);
}

bool is_sf2(const uint8_t* data, size_t length)
{
    return data && length >= 12 && u32(data) == fourcc("RIFF") && u32(data + 8) == fourcc("sfbk");
}

ReadAtFn memory_source(const uint8_t* data, size_t length)
{
    return [data, length](uint64_t offset, void* buffer, size_t count) -> bool {
        if (!data || offset > length || count > length - offset) return false;
        if (count) std::memcpy(buffer, data + offset, count);
        return true;
    };
}

DlsImage whole_file_image(uint64_t file_size)
{
    DlsImage img;
    img.size = file_size;
    if (file_size) img.pieces.push_back({0, 0, 0, static_cast<uint32_t>(std::min<uint64_t>(file_size, 0xFFFFFFFFu))});
    return img;
}

bool DlsImage::read(const ReadAtFn& source, uint64_t at, void* out, size_t count) const
{
    if (at > size || count > size - at) return false;
    uint8_t* o = static_cast<uint8_t*>(out);
    while (count) {
        // the first piece that ends after `at`
        auto it = std::upper_bound(pieces.begin(), pieces.end(), at,
                                   [](uint64_t v, const Piece& p) { return v < p.image_at + p.bytes; });
        size_t n;
        if (it != pieces.end() && at >= it->image_at) {
            n = static_cast<size_t>(std::min<uint64_t>(count, it->image_at + it->bytes - at));
            if (!source(it->source_at + (at - it->image_at), o, n)) return false;
        } else {
            const uint64_t skipped = (it == pieces.begin()) ? 0 : ((it - 1)->image_at - (it - 1)->head_at + (it - 1)->bytes);
            const uint64_t limit = (it == pieces.end()) ? size : it->image_at;
            n = static_cast<size_t>(std::min<uint64_t>(count, limit - at));
            if (at - skipped + n > head.size()) return false;
            std::memcpy(o, head.data() + (at - skipped), n);
        }
        o += n; at += n; count -= n;
    }
    return true;
}

bool ImageReader::read_on(uint64_t at, uint8_t* out, size_t count)
{
    if (at > image_.size || count > image_.size - at) return false;
    while (count) {
        if (at < from_ || at >= to_) {   // find the stretch that holds `at` (as DlsImage::read does)
            const std::vector<DlsImage::Piece>& pieces = image_.pieces;
            auto it = std::upper_bound(pieces.begin(), pieces.end(), at,
                                       [](uint64_t v, const DlsImage::Piece& p) { return v < p.image_at + p.bytes; });
            if (it != pieces.end() && at >= it->image_at) {   // sample bytes
                const uint64_t left = it->image_at + it->bytes - at, src = it->source_at + (at - it->image_at);
                if (count >= kWindow) {   // a large request goes straight to its place
                    const size_t n = static_cast<size_t>(std::min<uint64_t>(count, left));
                    if (!source_(src, out, n)) return false;
                    out += n; at += n; count -= n;
                    continue;
                }
                if (window_.empty()) window_.resize(kWindow);
                const size_t n = static_cast<size_t>(std::min(static_cast<uint64_t>(kWindow), left));
                from_ = to_ = 0;   // the window's old bytes are gone, also when the source fails
                if (!source_(src, window_.data(), n)) {   // a source that gives only the bytes asked for: as without a window
                    const size_t k = static_cast<size_t>(std::min<uint64_t>(count, left));
                    if (!source_(src, out, k)) return false;
                    out += k; at += k; count -= k;
                    continue;
                }
                view_ = window_.data(); from_ = at; to_ = at + n;
            } else {   // header bytes
                const uint64_t start = it == pieces.begin() ? 0 : (it - 1)->image_at + (it - 1)->bytes;
                const uint64_t head_at = it == pieces.begin() ? 0 : (it - 1)->head_at;
                const uint64_t end = it == pieces.end() ? image_.size : it->image_at;
                if (head_at + (end - start) > image_.head.size()) return false;
                view_ = image_.head.data() + static_cast<size_t>(head_at); from_ = start; to_ = end;
            }
        }
        const size_t n = static_cast<size_t>(std::min<uint64_t>(count, to_ - at));
        std::memcpy(out, view_ + static_cast<size_t>(at - from_), n);
        out += n; at += n; count -= n;
    }
    return true;
}

bool convert_to_dls(const uint8_t* data, size_t length, std::vector<uint8_t>& dls, std::string& error, ConvertStats* stats_out)
{
    dls.clear();
    DlsImage img;
    const ReadAtFn src = memory_source(data, length);
    if (!convert_file_to_image(src, data ? length : 0, img, error, stats_out)) return false;
    std::vector<uint8_t> out(static_cast<size_t>(img.size));
    if (!img.read(src, 0, out.data(), out.size())) { error = "The SF2 file could not be read completely."; return false; }
    dls.swap(out);
    return true;
}

bool convert_file_to_image(const ReadAtFn& read, uint64_t length, DlsImage& image, std::string& error, ConvertStats* stats_out,
                           uint64_t budget_bytes)
{
    image = DlsImage();
    ConvertStats st;
    Sf2 f;
    if (!parse(read, length, f, error)) return false;
    st.zone_work_limit = max_zone_work(f.pdta_bytes.size());
    st.sounds_limit = max_sounds(length);

    std::vector<Wave> waves;
    std::map<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>, int> wave_of;   // start, end, loop start, loop length, rate
    std::vector<Inst> insts;
    uint32_t total_regions = 0;

    for (uint32_t pi = 0; pi + 1 < f.n_phdr; ++pi) {
        const uint8_t* ph = f.phdr + 38 * pi;
        const uint32_t program = u16(ph + 20), bank = u16(ph + 22), b0 = u16(ph + 24), b1 = u16(ph + 38 + 24);
        if (b0 > b1 || b1 >= f.n_pbag) { error = "The SF2 file's preset list is damaged."; return false; }
        if (program > 127 || bank > 128) { st.presets_skipped++; continue; }
        Inst out; out.bank = bank == 128 ? kDrumBankFlag : (bank << 8); out.program = program;
        out.name.assign(reinterpret_cast<const char*>(ph), strnlen_(reinterpret_cast<const char*>(ph), 20));
        Zone pglobal; bool have_pglobal = false;
        for (uint32_t pb = b0; pb < b1; ++pb) {
            Zone pz;
            if (!read_zone(f.pbag, f.n_pbag, pb, f.pgen, f.n_pgen, f.pmod, f.n_pmod, false, pz, st, error)) return false;
            if (pz.link < 0) { if (pb == b0) { pglobal = pz; have_pglobal = true; } continue; }
            if (static_cast<uint32_t>(pz.link) + 1 >= f.n_inst) { error = "A preset in the SF2 file refers to a missing instrument."; return false; }
            const uint8_t* ih = f.inst + 22 * pz.link;
            const uint32_t i0 = u16(ih + 20), i1 = u16(ih + 22 + 20);
            if (i0 > i1 || i1 >= f.n_ibag) { error = "The SF2 file's instrument list is damaged."; return false; }
            Zone iglobal; bool have_iglobal = false;
            std::map<int, int> key_groups;
            for (uint32_t ib = i0; ib < i1; ++ib) {
                Zone iz;
                if (!read_zone(f.ibag, f.n_ibag, ib, f.igen, f.n_igen, f.imod, f.n_imod, true, iz, st, error)) return false;
                if (iz.link < 0) { if (ib == i0) { iglobal = iz; have_iglobal = true; } continue; }
                if (static_cast<uint32_t>(iz.link) + 1 >= f.n_shdr) { error = "An instrument in the SF2 file refers to a missing sample."; return false; }
                // Generator values: instrument zone, else instrument global zone, else default; then preset (zone, else global) added.
                int g[G_count];
                for (int k = 0; k < G_count; ++k) {
                    g[k] = iz.set[k] ? iz.val[k] : (have_iglobal && iglobal.set[k]) ? iglobal.val[k] : default_gen(k);
                    if (preset_may_add(k)) {
                        if (pz.set[k]) g[k] += pz.val[k];
                        else if (have_pglobal && pglobal.set[k]) g[k] += pglobal.val[k];
                    }
                }
                const Zone& ik = (iz.key_set || !have_iglobal) ? iz : iglobal;
                const Zone& iv = (iz.vel_set || !have_iglobal) ? iz : iglobal;
                const Zone& pk = (pz.key_set || !have_pglobal) ? pz : pglobal;
                const Zone& pv = (pz.vel_set || !have_pglobal) ? pz : pglobal;
                Region r;
                r.key_lo = std::max(ik.key_lo, pk.key_lo); r.key_hi = std::min(ik.key_hi, pk.key_hi);
                r.vel_lo = std::max(iv.vel_lo, pv.vel_lo); r.vel_hi = std::min(iv.vel_hi, pv.vel_hi);
                const uint8_t* sh = f.shdr + 46 * iz.link;
                const uint32_t s_start = u32(sh + 20), s_end = u32(sh + 24), s_ls = u32(sh + 28), s_le = u32(sh + 32), rate = u32(sh + 36);
                const int s_pitch = sh[40], s_corr = static_cast<int8_t>(sh[41]);
                const uint16_t s_type = u16(sh + 44);
                // SF3 (and other compressed soundfonts) mark compressed samples with 0x10; their bytes are Ogg Vorbis, not 16-bit
                // samples, and would play as noise. Refuse the file rather than play part of it.
                if (s_type & kSampleCompressed) { error = kSf3Refused; return false; }
                // a preset zone and an instrument zone whose key (or velocity) ranges do not overlap: no note can ever play
                // this pair, in any SF2 player. Common and harmless: drum kits whose preset zones each pick a span of keys from one
                // big instrument of single-key zones (SGM-V2.01: 12,788 such pairs), velocity layers at both levels.
                if (r.key_lo > r.key_hi || r.vel_lo > r.vel_hi) { st.regions_skipped++; st.regions_never_heard++; continue; }
                if ((s_type & 0x8000) || rate < 400 || rate > 384000) { st.regions_skipped++; continue; }
                int64_t start = int64_t(s_start) + g[G_startAddrsOffset] + 32768LL * g[G_startAddrsCoarse];
                int64_t endp = int64_t(s_end) + g[G_endAddrsOffset] + 32768LL * g[G_endAddrsCoarse];
                int64_t ls = int64_t(s_ls) + g[G_startloopAddrsOffset] + 32768LL * g[G_startloopAddrsCoarse];
                int64_t le = int64_t(s_le) + g[G_endloopAddrsOffset] + 32768LL * g[G_endloopAddrsCoarse];
                start = std::max<int64_t>(0, std::min<int64_t>(start, f.smpl_frames));
                endp = std::max<int64_t>(start, std::min<int64_t>(endp, f.smpl_frames));
                const int mode = g[G_sampleModes] & 3;
                uint32_t loop_start = 0, loop_len = 0;
                if ((mode == 1 || mode == 3) && ls >= start && le > ls + 1) {
                    // One sample after the loop end is taken along; SF2 keeps 46 after each sample, so extend if needed. Sonivox can do
                    // without it (its reader keeps a place after a loop's end), so a loop that ends on the file's last frame, or at the end of the largest
                    // recording, goes without: the first was left out (the note ended at once), the second made the recording too large (no sound).
                    if (le + 1 > endp && le <= f.smpl_frames) endp = std::min<int64_t>(le + 1, f.smpl_frames);
                    if (endp == le + 1 && (endp - start) * 2 == int64_t(kMaxWaveBytes) + 2) endp = le;
                    if (le <= endp) { loop_start = static_cast<uint32_t>(ls - start); loop_len = static_cast<uint32_t>(le - ls); }
                }
                if (endp - start < 2 || (endp - start) * 2 > kMaxWaveBytes) {
                    st.regions_skipped++;
                    if (endp - start >= 2) st.regions_too_big++;
                    continue;
                }
                // the rate is part of the key. Two sample headers may share the same bytes at different rates (a sound
                // reused an octave apart); each gets its own piece. Before, the second was left out (no sound for those zones).
                const auto key = std::make_tuple(static_cast<uint32_t>(start), static_cast<uint32_t>(endp), loop_start, loop_len, rate);
                auto it = wave_of.find(key);
                if (it == wave_of.end()) {
                    if (budget_bytes == 0 && waves.size() >= kMaxWaves) { error = "The soundfont has more sample pieces than Sonivox can hold (at most 65,535)."; return false; }
                    it = wave_of.emplace(key, static_cast<int>(waves.size())).first;
                    waves.push_back({static_cast<uint32_t>(start), static_cast<uint32_t>(endp), rate, loop_start, loop_len});
                }
                r.wave = it->second; r.loop_start = loop_start; r.loop_len = loop_len;
                r.unity = g[G_overridingRootKey] >= 0 && g[G_overridingRootKey] <= 127 ? g[G_overridingRootKey] : (s_pitch <= 127 ? s_pitch : 60);
                const int scale = clampi(g[G_scaleTuning], 0, 1200);
                r.fine = clampi(g[G_coarseTune] * 100 + g[G_fineTune] + s_corr + r.unity * (100 - scale), -32768, 32767);
                // attenuation at 0.4 of its value, as FluidSynth does by default (copying the EMU8000 sound cards most
                // soundfonts were voiced on); pedrolcl's eas_sf2.c does the same (idea only, no code taken).
                r.atten_cb = (clampi(g[G_initialAttenuation], 0, 1440) * 2 + 2) / 5;
                r.key_group = 0;
                if (g[G_exclusiveClass] > 0) {
                    auto kg = key_groups.find(g[G_exclusiveClass]);
                    if (kg == key_groups.end() && key_groups.size() < 15) kg = key_groups.emplace(g[G_exclusiveClass], static_cast<int>(key_groups.size()) + 1).first;
                    if (kg != key_groups.end()) r.key_group = kg->second; else st.key_groups_dropped++;
                }
                // selection (instrument zone, else instrument global zone; only our SFZ converter writes these).
                if (const Zone* q = iz.sel_set ? &iz : (have_iglobal && iglobal.sel_set) ? &iglobal : nullptr) {
                    r.sel = true;
                    if (q->sel_set & 1) { r.seq_len = clampi(q->sel[0], 1, 100); r.seq_pos = clampi(q->sel[1], 1, 100); }
                    if (q->sel_set & 4) r.rand_lo = q->sel[2];
                    if (q->sel_set & 8) r.rand_hi = q->sel[3];
                    if ((q->sel_set & 16) && (q->sel[4] == 1 || q->sel[4] == 2)) r.trigger = q->sel[4];
                }
                // Modulator routes as generators: instrument zone, else instrument global zone, else SF2's default; then the
                // preset zone's (else the preset global zone's) added (SF2 2.01 sections 9.5.1-9.5.3).
                int mb[M_ROUTES], ms[M_ROUTES];
                for (int k = 0; k < M_ROUTES; ++k) {
                    const Zone* iq = iz.mset[k] ? &iz : (have_iglobal && iglobal.mset[k]) ? &iglobal : nullptr;
                    mb[k] = iq ? iq->mbase[k] : default_base(k);
                    ms[k] = iq ? iq->mslope[k] : default_slope(k);
                    const Zone* pq = pz.mset[k] ? &pz : (have_pglobal && pglobal.mset[k]) ? &pglobal : nullptr;
                    if (pq) { mb[k] += pq->mbase[k]; ms[k] += pq->mslope[k]; }
                }
                build_art(g, mb, ms, r.art);
                out.regions.push_back(std::move(r));
                if (++total_regions > kMaxRegions && budget_bytes == 0) { error = "The soundfont has more sounds than Sonivox can hold (at most 1,048,575)."; return false; }
                if (total_regions > st.sounds_limit) { error = kTooMuchWork; return false; }   // each takes about 1 KB
            }
        }
        if (out.regions.empty()) { st.presets_skipped++; continue; }
        if (insts.size() >= kMaxInstruments && budget_bytes == 0) { error = "The soundfont has more presets than Sonivox can hold (at most 4,096)."; return false; }
        insts.push_back(std::move(out));
    }
    if (insts.empty()) { error = "The soundfont has no preset Sonivox can play."; return false; }
    st.presets_total = static_cast<uint32_t>(insts.size());
    if (budget_bytes != 0 && !select_partial(insts, waves, total_regions, budget_bytes, st, error)) return false;
    if (budget_bytes == 0) {   // refuse before writing anything when the samples alone pass Sonivox's limit
        uint64_t sample_bytes = 0;
        for (const Wave& wv : waves) sample_bytes += 2 * static_cast<uint64_t>(wv.end - wv.start);
        if (sample_bytes > kMaxImageBytes) { error = kImageTooLarge; return false; }
    }

    Writer w;
    {   // room for all header bytes at once (grown bit by bit, they were copied again and again and took up to half as much more)
        size_t room = 256 + 44 * insts.size() + 92 * waves.size();
        for (const Inst& in : insts) for (const Region& r : in.regions) room += 140 + r.art.size();
        w.b.reserve(room); w.pieces.reserve(waves.size());
    }
    const size_t riff = w.open("RIFF", "DLS ");
    { const size_t c = w.open("colh"); w.put32(static_cast<uint32_t>(insts.size())); w.close(c); }
    const size_t lins = w.open("LIST", "lins");
    for (const Inst& in : insts) {
        const size_t ins = w.open("LIST", "ins ");
        { const size_t c = w.open("insh"); w.put32(static_cast<uint32_t>(in.regions.size())); w.put32(in.bank); w.put32(in.program); w.close(c); }
        const size_t lrgn = w.open("LIST", "lrgn");
        for (const Region& r : in.regions) {
            const size_t rgn = w.open("LIST", "rgn2");
            { const size_t c = w.open("rgnh"); w.put16(r.key_lo); w.put16(r.key_hi); w.put16(r.vel_lo); w.put16(r.vel_hi);
              w.put16(kRgnSelfNonExclusive); w.put16(r.key_group); w.close(c); }
            { const size_t c = w.open("wsmp"); w.put32(20); w.put16(r.unity); w.put16(static_cast<uint16_t>(r.fine));
              w.put32(static_cast<uint32_t>(-r.atten_cb * 65536)); w.put32(0); w.put32(r.loop_len ? 1 : 0);
              if (r.loop_len) { w.put32(16); w.put32(0); w.put32(r.loop_start); w.put32(r.loop_len); }
              w.close(c); }
            { const size_t c = w.open("wlnk"); w.put16(0); w.put16(0); w.put32(1); w.put32(static_cast<uint32_t>(r.wave)); w.close(c); }
            // private chunk (Sonivox ignored unknown chunks before change 20): flags (0), sequence length | position
            // << 8, random low, random high.
            // flags bit 1 = trigger=release, bit 2 = release_key (Sonivox MIDIBN_RGN_RELEASE / _RELEASE_KEY).
            if (r.sel) { const size_t c = w.open("mbsz"); w.put16(r.trigger == 1 ? 2u : r.trigger == 2 ? 4u : 0u); w.put16(static_cast<uint32_t>(r.seq_len | (r.seq_pos << 8)));
              w.put16(static_cast<uint32_t>(r.rand_lo)); w.put16(static_cast<uint32_t>(r.rand_hi)); w.close(c); }
            const size_t lar2 = w.open("LIST", "lar2");
            { const size_t c = w.open("art2"); w.put32(8); w.put32(static_cast<uint32_t>(r.art.size() / 12));
              w.b.insert(w.b.end(), r.art.begin(), r.art.end()); w.close(c); }
            w.close(lar2); w.close(rgn);
        }
        w.close(lrgn); w.close(ins);
    }
    w.close(lins);
    const size_t ptbl = w.open("ptbl"); w.put32(8); w.put32(static_cast<uint32_t>(waves.size()));
    const size_t cues = w.b.size();
    for (size_t i = 0; i < waves.size(); ++i) w.put32(0);
    w.close(ptbl);
    const size_t wvpl = w.open("LIST", "wvpl");
    const size_t wvpl_base = wvpl + 8;   // offsets count from the first byte after the "wvpl" type
    for (size_t i = 0; i < waves.size(); ++i) {
        const Wave& wv = waves[i];
        const uint32_t off = static_cast<uint32_t>(w.vend() - w.vpos(wvpl_base));
        for (int k = 0; k < 4; ++k) w.b[cues + 4 * i + k] = static_cast<uint8_t>(off >> (8 * k));
        const size_t wave = w.open("LIST", "wave");
        { const size_t c = w.open("fmt "); w.put16(1); w.put16(1); w.put32(wv.rate); w.put32(wv.rate * 2); w.put16(2); w.put16(16); w.close(c); }
        { const size_t c = w.open("wsmp"); w.put32(20); w.put16(60); w.put16(0); w.put32(0); w.put32(0); w.put32(wv.loop_len ? 1 : 0);
          if (wv.loop_len) { w.put32(16); w.put32(0); w.put32(wv.loop_start); w.put32(wv.loop_len); }
          w.close(c); }
        { const size_t c = w.open("data");   // the bytes stay in the source; read when Sonivox copies them
          w.samples(f.smpl_at + 2 * static_cast<uint64_t>(wv.start), static_cast<uint32_t>(2 * (wv.end - wv.start))); w.close(c); }
        w.close(wave);
    }
    w.close(wvpl);
    // an INFO list after the wave pool. Sonivox's list loops end 4 bytes past each nested list (the LIST size
    // counts the form type), so a wave pool that ends the file made it read past the end (EAS_EOF, every image refused).
    // The engine is corrected too (README item 13); this keeps the image loadable by an uncorrected copy as well.
    {
        const size_t info = w.open("LIST", "INFO");
        const char name[] = "Converted from SF2 by MIDIBottleneck";   // 36 characters + NUL = 37, padded to 38 by close()
        const size_t c = w.open("INAM"); w.b.insert(w.b.end(), name, name + sizeof name); w.close(c);
        w.close(info);
    }
    w.close(riff);

    st.presets = static_cast<uint32_t>(insts.size()); st.regions = total_regions; st.waves = static_cast<uint32_t>(waves.size());
    if (w.vend() > kMaxImageBytes) { error = kImageTooLarge; return false; }
    if (stats_out) *stats_out = st;
    image.head.swap(w.b);
    image.pieces.swap(w.pieces);
    image.size = image.head.size() + w.skipped;
    return true;
}

} // namespace sf2
} // namespace midibn

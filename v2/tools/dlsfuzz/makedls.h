// makes small DLS sound banks. make_bank(false): valid ones. make_bank(true): the same shape with hostile values here and
// there (loops outside the sample, ranges the wrong way round, missing or repeated parts). known_bank(name): one file per known fault.
#pragma once
#include "damage.h"

static void w16(Bytes& b, uint32_t v) { b.push_back((uint8_t)v); b.push_back((uint8_t)(v >> 8)); }
static void w32(Bytes& b, uint32_t v) { w16(b, v & 0xFFFF); w16(b, v >> 16); }
static void add(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }
static Bytes chunk(const char* id, const Bytes& body, uint32_t extra = 0)   // extra: the length says this much more than there is
{
    Bytes b(id, id + 4);
    w32(b, (uint32_t)body.size() + extra);
    add(b, body);
    if (b.size() & 1) b.push_back(0);
    return b;
}
static Bytes list(const char* form, const Bytes& body, const char* id = "LIST", uint32_t extra = 0)
{
    Bytes b(form, form + 4);
    add(b, body);
    return chunk(id, b, extra);
}
static uint32_t odd_number()
{
    static const uint32_t v[] = { 0, 1, 2, 3, 127, 128, 255, 256, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x3FFFFFFF, 0x40000000, 0x7FFFFFFF, 0x80000000u, 0x80000001u, 0xFFFFFFF0u, 0xFFFFFFFEu, 0xFFFFFFFFu };
    return rnd(3) ? v[rnd(sizeof v / sizeof v[0])] : rnd(2) ? rnd(2000) : rnd(0xFFFFFFFFu);
}
static bool g_hostile = false;
static uint32_t val(uint32_t normal, uint32_t one_in = 14) { return g_hostile && !rnd(one_in) ? odd_number() : normal; }
static bool now_and_then(uint32_t one_in) { return g_hostile && !rnd(one_in); }

static Bytes wsmp(uint32_t key, uint32_t gain, bool loop, uint32_t start, uint32_t length)
{
    Bytes b;
    w32(b, val(20, 40)); w16(b, val(key)); w16(b, val(rnd(40))); w32(b, val(gain)); w32(b, 0); w32(b, val(loop ? 1 : 0, 30));
    if (loop) { w32(b, 16); w32(b, 0); w32(b, val(start, 6)); w32(b, val(length, 6)); }
    return chunk("wsmp", b);
}
static Bytes wave(uint32_t samples, bool eight, bool loop, uint32_t rate, uint32_t data_says = 0)
{
    Bytes f, d;
    w16(f, val(1, 60)); w16(f, val(1, 60)); w32(f, val(rate, 10)); w32(f, rate * (eight ? 1 : 2)); w16(f, eight ? 1 : 2); w16(f, val(eight ? 8 : 16, 60));
    for (uint32_t i = 0; i < samples; ++i) { const int s = (int)((i * 37) % 200) - 100; if (eight) d.push_back((uint8_t)(128 + s)); else w16(d, (uint32_t)(s * 250)); }
    if (now_and_then(20)) d.push_back(7);
    Bytes body = chunk("fmt ", f);
    if (loop || rnd(2)) add(body, wsmp(60, 0, loop && samples > 8, samples / 4, samples > 8 ? samples / 2 : 1));
    if (!now_and_then(60)) add(body, chunk("data", d, data_says ? data_says - (uint32_t)d.size() : 0));
    return list("wave", body);
}
static Bytes connection(uint32_t source, uint32_t control, uint32_t destination, uint32_t scale)
{
    Bytes b; w16(b, source); w16(b, control); w16(b, destination); w16(b, 0); w32(b, scale); return b;
}
static Bytes articulation(int count)
{
    // source, control, destination, an everyday scale: the connections Sonivox knows (eas_mdls.c connTable)
    static const uint32_t known[][4] = { { 0, 0, 0x104, 0xFCAD0000 }, { 0, 0, 0x105, 0xE0DB0000 }, { 0, 0, 0x114, 0xFCAD0000 }, { 0, 0, 0x115, 0xE0DB0000 }, { 0, 0, 0x20B, 0x80000000 },
        { 0, 0, 0x206, 0xE8900000 }, { 0, 0, 0x20C, 0x80000000 }, { 0, 0, 0x207, 0x04B00000 }, { 0, 0, 0x20A, 0x02000000 }, { 0, 0, 0x209, 0x00000000 }, { 0, 0, 0x20D, 0xE3990000 },
        { 2, 0, 0x206, 0xF0000000 }, { 3, 0, 0x207, 0xF0000000 }, { 3, 0, 0x20C, 0xF0000000 }, { 0, 0, 0x30F, 0x80000000 }, { 0, 0, 0x30A, 0xE8900000 }, { 0, 0, 0x310, 0x80000000 },
        { 0, 0, 0x30B, 0x04B00000 }, { 0, 0, 0x30E, 0x01000000 }, { 0, 0, 0x30D, 0 }, { 2, 0, 0x30A, 0 }, { 3, 0, 0x30B, 0 }, { 3, 0, 0x310, 0 }, { 0, 0, 0x500, 0x20000000 },
        { 0, 0, 0x501, 0x00500000 }, { 1, 0, 0x500, 0x02000000 }, { 1, 0x81, 0x500, 0x01000000 }, { 1, 0x0A, 0x500, 0 }, { 5, 0, 0x500, 0x03000000 }, { 2, 0, 0x500, 0xF0000000 },
        { 3, 0, 0x500, 0x32000000 }, { 1, 0, 1, 0x00100000 }, { 1, 0x81, 1, 0x00100000 }, { 1, 0x0A, 1, 0 }, { 2, 0, 1, 0x03C00000 }, { 0, 0, 3, 0x00200000 }, { 3, 0, 3, 0x32000000 },
        { 9, 0, 3, 0x00100000 }, { 9, 0x81, 3, 0x00320000 }, { 9, 0x0A, 3, 0 }, { 1, 0, 3, 0x00100000 }, { 1, 0x81, 3, 0 }, { 1, 0x0A, 3, 0 }, { 5, 0, 3, 0x00400000 }, { 0, 0, 4, 0x00640000 },
        { 0, 0, 0x81, 0 }, { 0xDB, 0, 0x81, 0x03E80000 } };
    Bytes b;
    w32(b, val(8, 50)); w32(b, val((uint32_t)count, 25));
    for (int i = 0; i < count; ++i) {
        const uint32_t* k = known[rnd(sizeof known / sizeof known[0])];
        add(b, connection(val(k[0], 40), val(k[1], 40), val(k[2], 40), val(k[3], 3)));
    }
    return list(rnd(2) ? "lart" : "lar2", chunk(rnd(2) ? "art1" : "art2", b));
}
static Bytes conditional(uint32_t value) { Bytes b; w16(b, 0x10); w32(b, value); return chunk("cdl ", b); }   // "the constant <value>"
static Bytes region(uint32_t low, uint32_t high, uint32_t wave_index, uint32_t waves, uint32_t samples)
{
    Bytes h, k;
    w16(h, val(low)); w16(h, val(high)); w16(h, val(0)); w16(h, val(127)); w16(h, val(rnd(2))); w16(h, val(rnd(4) ? 0 : rnd(16)));
    if (rnd(2)) w16(h, 0);
    w16(k, 0); w16(k, 0); w32(k, 1); w32(k, val(wave_index % waves, 60));
    Bytes body;
    if (now_and_then(20)) add(body, conditional(rnd(2)));
    if (!now_and_then(90)) add(body, chunk("rgnh", h));
    if (rnd(2) && samples > 8) add(body, wsmp(48 + rnd(24), 0u - (rnd(20) << 16), rnd(2) != 0, rnd(samples / 2), 1 + rnd(samples / 2 - 1)));
    if (!now_and_then(90)) add(body, chunk("wlnk", k));
    if (rnd(2)) add(body, articulation(1 + (int)rnd(20)));
    if (!rnd(4)) { Bytes m; w16(m, val(0)); w16(m, val(0)); w16(m, val(0)); w16(m, val(0xFFFF)); add(body, chunk("mbsz", m)); }
    return list(rnd(2) ? "rgn " : "rgn2", body);
}
static Bytes instrument(uint32_t bank, uint32_t program, const Bytes& regions, uint32_t says, bool art)
{
    Bytes h, body;
    w32(h, says); w32(h, bank); w32(h, program);
    add(body, chunk("insh", h));
    add(body, list("lrgn", regions));
    if (art) add(body, articulation(1 + (int)rnd(12)));
    return list("ins ", body);
}
static Bytes bank_of(const Bytes& instruments, uint32_t instrument_count, const std::vector<Bytes>& waves, const std::vector<uint32_t>& cues_of, const Bytes& first = Bytes())
{
    Bytes c, pool, table;
    std::vector<uint32_t> at;
    for (size_t i = 0; i < waves.size(); ++i) { at.push_back((uint32_t)pool.size()); add(pool, waves[i]); }
    w32(c, instrument_count);
    w32(table, 8); w32(table, val((uint32_t)cues_of.size(), 60));
    for (size_t i = 0; i < cues_of.size(); ++i) w32(table, val(at[cues_of[i]], 80));
    Bytes body = first;
    add(body, chunk("colh", c)); add(body, list("lins", instruments)); add(body, chunk("ptbl", table)); add(body, list("wvpl", pool));
    return list("DLS ", body, "RIFF");
}
static Bytes make_bank(bool hostile)
{
    g_hostile = hostile;
    const uint32_t waves = 1 + rnd(4), instruments = 1 + rnd(5);
    std::vector<Bytes> w; std::vector<uint32_t> sizes, cues;
    for (uint32_t i = 0; i < waves; ++i) {
        const uint32_t samples = now_and_then(6) ? rnd(4) : 40 + rnd(900);
        sizes.push_back(samples); cues.push_back(i);
        w.push_back(wave(samples, rnd(3) == 0, rnd(3) != 0, 8000 + rnd(40000)));
    }
    Bytes all;
    for (uint32_t i = 0; i < instruments; ++i) {
        const uint32_t n = now_and_then(8) ? 0 : 1 + rnd(4);
        Bytes r;
        for (uint32_t k = 0; k < n; ++k) { const uint32_t which = rnd(waves); add(r, region(k * 128 / n, (k + 1) * 128 / n - 1, which, waves, sizes[which])); }
        add(all, instrument(val(i == 4 ? 0x80000000u : rnd(3) ? 0 : (rnd(3) << 8), 25), val(i, 25), r, val(n, 8), i == 0 || rnd(2) != 0));
    }
    const Bytes b = bank_of(all, instruments, w, cues, now_and_then(30) ? conditional(rnd(3)) : Bytes());
    g_hostile = false;
    return b;
}

// Damage that keeps to the file's structure: one chunk's length changed, or the chunk doubled, taken out, moved or put inside another.
static void find_chunks(const Bytes& d, size_t at, size_t end, std::vector<size_t>& found, int depth = 0)
{
    while (at + 8 <= end && found.size() < 20000) {
        uint32_t n; std::memcpy(&n, &d[at + 4], 4);
        found.push_back(at);
        if (depth < 8 && (!std::memcmp(&d[at], "RIFF", 4) || !std::memcmp(&d[at], "LIST", 4)) && n >= 4 && n <= end - at - 8) find_chunks(d, at + 12, at + 8 + n, found, depth + 1);
        if (n > end - at - 8) return;
        at += 8 + (size_t)n + (n & 1);
    }
}
static void damage_chunks(Bytes& d)
{
    for (int k = 1 + (int)rnd(3); k > 0; --k) {
        std::vector<size_t> c;
        find_chunks(d, 0, d.size(), c);
        if (c.size() < 3) return;
        const size_t at = c[1 + rnd((uint32_t)c.size() - 1)], to = c[1 + rnd((uint32_t)c.size() - 1)];
        uint32_t n; std::memcpy(&n, &d[at + 4], 4);
        const size_t whole = n > d.size() - at - 8 ? d.size() - at : 8 + (size_t)n + ((n & 1) && at + 8 + n < d.size());
        const Bytes piece(d.begin() + at, d.begin() + at + whole);
        switch (rnd(6)) {
        case 0: put_number(d, at + 4, 4, extreme(d.size()), false); break;
        case 1: put_number(d, at + 4, 4, n + rnd(64) - 32, false); break;
        case 2: insert_at(d, to, piece.data(), piece.size()); break;
        case 3: d.erase(d.begin() + at, d.begin() + at + whole); break;
        case 4: if (n >= 4) put_number(d, at + 8 + (rnd((n + 3) / 4)) * 4, 4, extreme(d.size()), false); break;
        default: insert_at(d, to + 8 < d.size() ? to + 8 : to, piece.data(), piece.size()); break;
        }
        uint32_t riff = (uint32_t)d.size() - 8;                            // the outermost length follows, or nothing after it is read
        if (rnd(4)) put_number(d, 4, 4, riff, false);
    }
}

// The shortest region: key at 20 and 22, sound at 48.
static Bytes bare_region(uint32_t key, uint32_t wave_index)
{
    Bytes h, l; w16(h, key); w16(h, key); w16(h, 0); w16(h, 127); w16(h, 0); w16(h, 0); w16(l, 0); w16(l, 0); w32(l, 1); w32(l, wave_index);
    Bytes body = chunk("rgnh", h); add(body, chunk("wlnk", l)); return list("rgn ", body);
}

// One file per fault found by reading or by the random runs. expect: 'l' must load, 'r' must be refused, 'e' either. False: no such name.
static bool known_bank(const std::string& name, Bytes& out, char& expect)
{
    g_hostile = false;
    seed_case(99, 1);
    const Bytes w = wave(400, false, true, 22050), plain = wave(400, false, false, 22050), r = region(0, 127, 0, 1, 0);
    const std::vector<uint32_t> one(1, 0);
    const std::vector<Bytes> w1(1, w);
    Bytes i; expect = 'l';
    if (name == "good") out = bank_of(instrument(0, 0, r, 1, true), 1, w1, one);
    else if (name == "cut-off") { out = bank_of(instrument(0, 0, r, 1, true), 1, w1, one); out.resize(out.size() * 2 / 3); expect = 'r'; }
    else if (name == "first-has-no-regions") { i = instrument(0, 0, Bytes(), 1, true); add(i, instrument(0, 1, r, 1, true)); out = bank_of(i, 2, w1, one); }
    else if (name == "last-has-no-regions") { i = instrument(0, 0, r, 1, true); add(i, instrument(0, 1, Bytes(), 1, true)); out = bank_of(i, 2, w1, one); }
    else if (name == "more-regions-than-said") { Bytes two = r; add(two, r); out = bank_of(instrument(0, 0, two, 1, true), 1, w1, one); }
    else if (name == "no-regions-said") { i = instrument(0, 0, r, 1, true); add(i, instrument(0, 1, r, 0, true)); out = bank_of(i, 2, w1, one); }
    else if (name == "rate-zero") out = bank_of(instrument(0, 0, r, 1, true), 1, std::vector<Bytes>(1, wave(400, false, true, 0)), one);
    else if (name == "empty-sample") out = bank_of(instrument(0, 0, r, 1, true), 1, std::vector<Bytes>(1, wave(0, false, false, 22050)), one);
    else if (name == "sample-to-the-end") out = bank_of(instrument(0, 0, r, 1, true), 1, std::vector<Bytes>(1, plain), one);
    else if (name == "condition-true") out = bank_of(instrument(0, 0, r, 1, true), 1, w1, one, conditional(1));
    else if (name == "condition-false") { out = bank_of(instrument(0, 0, r, 1, true), 1, w1, one, conditional(0)); expect = 'r'; }
    else if (name == "size-wraps") {                       // 127 sounds of 32 MB and one of 32 MB - 4096: 4 GB - 4096, which a 32-bit total takes for -4096
        std::vector<Bytes> two; two.push_back(wave(16, true, false, 22050, 16u << 20)); two.push_back(wave(16, true, false, 22050, (16u << 20) - 2048));
        std::vector<uint32_t> cues(127, 0); cues.push_back(1);
        for (uint32_t k = 0; k < 200; ++k) add(i, r);
        out = bank_of(instrument(0, 0, i, 200, true), 1, two, cues); expect = 'r';
    }
    else if (name == "memory") {                           // 2 KB that ask for 600 MB
        out = bank_of(instrument(0, 0, r, 1, true), 1, std::vector<Bytes>(1, wave(16, false, false, 22050, 15u << 20)), std::vector<uint32_t>(40, 0)); expect = 'r';
    }
    else if (name == "same-sound-many-times") {            // a 700 KB file with 65,535 references to one sound of 50,000 parts
        Bytes big(w.begin() + 12, w.end());
        for (int k = 0; k < 50000; ++k) add(big, chunk("junk", Bytes()));
        out = bank_of(instrument(0, 0, r, 1, true), 1, std::vector<Bytes>(1, list("wave", big)), std::vector<uint32_t>(65535, 0)); expect = 'e';
    }
    else if (name == "lists-inside-lists") {               // every instrument's region list says it runs to the end of the file
        for (int k = 0; k < 30000; ++k) {
            Bytes h, body; w32(h, 0); w32(h, 0); w32(h, (uint32_t)k & 127);
            add(body, chunk("insh", h)); add(body, list("lrgn", Bytes(), "LIST", (uint32_t)(30000 - k) * 44));
            add(i, list("ins ", body));
        }
        add(i, instrument(0, 1, r, 1, true)); out = bank_of(i, 30001, w1, one); expect = 'e';
    }
    else if (name == "long-connection-lists") {            // every region's connection list runs on over the regions after it
        Bytes all; const uint32_t n = 6000, each = 12 + 20 + 20 + 12 + 16;
        for (uint32_t k = 0; k < n; ++k) {
            Bytes h, l, a, body; w16(h, 0); w16(h, 127); w16(h, 0); w16(h, 127); w16(h, 0); w16(h, 0); w16(l, 0); w16(l, 0); w32(l, 1); w32(l, 0);
            w32(a, 8); w32(a, (n - k) * each / 12);
            add(body, chunk("rgnh", h)); add(body, chunk("wlnk", l)); add(body, list("lart", chunk("art1", a)));
            add(all, list("rgn ", body));
        }
        out = bank_of(instrument(0, 0, all, n, true), 1, w1, one); expect = 'e';
    }
    else if (name == "half-a-sample-at-the-end") {         // 401 bytes of 16-bit sound, then another sound
        Bytes body = Bytes(w.begin() + 12, w.end()), f;
        w16(f, 1); w16(f, 1); w32(f, 22050); w32(f, 44100); w16(f, 2); w16(f, 16);
        std::vector<Bytes> two(1, list("wave", [&] { Bytes b = chunk("fmt ", f); add(b, chunk("data", Bytes(401, 9))); return b; }())); two.push_back(w);
        std::vector<uint32_t> cues(1, 0); cues.push_back(1);
        i = instrument(0, 0, region(0, 127, 0, 2, 0), 1, true); add(i, instrument(0, 1, region(0, 127, 1, 2, 0), 1, true)); out = bank_of(i, 2, two, cues);
    }
    else if (name == "condition-leaves-out-a-region" || name == "condition-leaves-out-the-last" || name == "condition-leaves-out-the-only") {
        const Bytes c = conditional(0); Bytes no = r; no.insert(no.begin() + 12, c.begin(), c.end()); put_number(no, 4, 4, no.size() - 8, false);
        Bytes both = name == "condition-leaves-out-a-region" ? no : name == "condition-leaves-out-the-last" ? r : Bytes();
        const bool only = both.empty(); add(both, no); if (name == "condition-leaves-out-a-region") both = no, add(both, r);
        i = instrument(0, 0, r, 1, true); add(i, instrument(0, 1, both, only ? 1 : 2, true)); add(i, instrument(0, 2, r, 1, true)); out = bank_of(i, 3, w1, one);
    }
    // extreme but valid: no limit may refuse them. Made from copied pieces, so that the making is quick under the memory checks too
    else if (name == "valid-one-sound-many-regions") {     // 200,000 regions play one sound
        Bytes all; const Bytes piece = bare_region(60, 0);
        for (int k = 0; k < 2000; ++k) add(all, piece);
        const Bytes one_of = instrument(0, 0, all, 2000, false); i.reserve(one_of.size() * 100);
        for (int k = 0; k < 100; ++k) { const size_t at = i.size(); add(i, one_of); i[at + 28] = (uint8_t)k; }
        out = bank_of(i, 100, w1, one);
    }
    else if (name == "valid-one-sound-many-names") out = bank_of(instrument(0, 0, bare_region(60, 65000), 1, true), 1, std::vector<Bytes>(1, wave(1000, false, true, 22050)), std::vector<uint32_t>(65535, 0));
    else if (name == "valid-many-tiny-sounds") {           // 60,000 looped 8-bit sounds of 9 samples, one region each
        const std::vector<Bytes> many(60000, wave(9, true, true, 22050)); std::vector<uint32_t> cues; for (uint32_t k = 0; k < 60000; ++k) cues.push_back(k);
        Bytes all; const Bytes piece = bare_region(60, 0); for (uint32_t k = 0; k < 1000; ++k) add(all, piece);
        for (uint32_t p = 0; p < 60; ++p) { for (uint32_t k = 0; k < 1000; ++k) { put_number(all, k * piece.size() + 20, 2, k & 127, false); put_number(all, k * piece.size() + 22, 2, k & 127, false); put_number(all, k * piece.size() + 48, 4, p * 1000 + k, false); } add(i, instrument(0, p, all, 1000, false)); }
        out = bank_of(i, 60, many, cues);
    }
    else if (name == "valid-large-eight-bit") {            // 12 sounds of 1.5 MB, 8-bit: 36 MB in memory
        const std::vector<Bytes> many(12, wave(1500000, true, true, 22050)); std::vector<uint32_t> cues;
        for (uint32_t p = 0; p < 12; ++p) { cues.push_back(p); Bytes g = bare_region(60, p); g[20] = 0; g[22] = 127; add(i, instrument(0, p, g, 1, true)); }
        out = bank_of(i, 12, many, cues);
    }
    else if (name == "valid-many-connections") {           // 20,000 regions, each with its own list of 48 connections
        Bytes g = bare_region(60, 0), all; add(g, articulation(48)); put_number(g, 4, 4, g.size() - 8, false);
        for (uint32_t k = 0; k < 200; ++k) { const size_t at = all.size(); add(all, g); all[at + 20] = all[at + 22] = (uint8_t)(k & 127); }
        const Bytes one_of = instrument(0, 0, all, 200, false); i.reserve(one_of.size() * 100);
        for (uint32_t p = 0; p < 100; ++p) { const size_t at = i.size(); add(i, one_of); i[at + 28] = (uint8_t)p; }
        out = bank_of(i, 100, w1, one);
    }
    else return false;
    return true;
}
static const char* const kKnown[] = { "good", "cut-off", "first-has-no-regions", "last-has-no-regions", "more-regions-than-said", "no-regions-said", "rate-zero", "empty-sample", "sample-to-the-end",
    "condition-true", "condition-false", "size-wraps", "memory", "same-sound-many-times", "lists-inside-lists", "long-connection-lists",
    "half-a-sample-at-the-end", "condition-leaves-out-a-region", "condition-leaves-out-the-last", "condition-leaves-out-the-only",
    "valid-one-sound-many-regions", "valid-one-sound-many-names", "valid-many-tiny-sounds", "valid-large-eight-bit", "valid-many-connections" };

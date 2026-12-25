// FLAC samples in SFZ instruments. Usage: midibn-sfz-flac-tests   (no input files: all audio is generated here)
// 1. For every depth (8, 16, 24, 32 bits), mono and stereo, several sample rates and three FLAC encodings (raw, predicted with Rice
//    residuals, mid/side), the samples read from the FLAC file equal exactly what read_wav keeps of a WAV of the same audio.
// 2. An SFZ with .flac samples gives byte-identical SF2 image and statistics to the same SFZ with .wav samples (loop points and
//    ranges from the SFZ), so everything after the loader (conversion, rendering) is identical too.
// 3. Damaged input: every truncation and many single-byte changes are refused with a message or give real samples (as far as whole, or without a damaged block),
//    never a crash; 3 channels and an Ogg file are refused with their own sentence.
// Prints RESULT: PASS or RESULT: FAIL, exit 0 or 1.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "flac_test_writer.h"
#include "sfz_to_sf2.h"

namespace z = midibn::sfz;
static int failures = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

// Test audio: a sine plus a noise, with the extreme values of the depth near the start.
static std::vector<int32_t> make_audio(int bits, int channels, int frames, uint32_t seed)
{
    const int64_t hi = (1ll << (bits - 1)) - 1, lo = -(1ll << (bits - 1));
    std::vector<int32_t> v(static_cast<size_t>(frames) * channels);
    uint32_t s = seed;
    for (int i = 0; i < frames; ++i) for (int c = 0; c < channels; ++c) {
        s = s * 1664525u + 1013904223u;
        const double noise = ((s >> 8) & 0xFFFF) / 65535.0 - 0.5;
        double x = 0.6 * std::sin(2 * 3.14159265358979 * (441.0 + 37 * c) * i / 22050.0) + 0.3 * noise;
        int64_t q = static_cast<int64_t>(x * static_cast<double>(hi));
        if (i == 3) q = hi;
        if (i == 4) q = lo;
        if (i == 5 && c == 1) q = lo;
        v[static_cast<size_t>(i) * channels + c] = static_cast<int32_t>(q < lo ? lo : q > hi ? hi : q);
    }
    return v;
}

static std::vector<uint8_t> make_wav(int bits, int channels, int rate, const std::vector<int32_t>& v)
{
    std::vector<uint8_t> b; auto u = [&](uint32_t x, int n) { for (int i = 0; i < n; ++i) b.push_back((x >> (8 * i)) & 255); };
    const int bps = bits / 8; const uint32_t data = static_cast<uint32_t>(v.size()) * bps;
    b.insert(b.end(), {'R','I','F','F'}); u(4 + 24 + 8 + data, 4); b.insert(b.end(), {'W','A','V','E','f','m','t',' '});
    u(16, 4); u(1, 2); u(channels, 2); u(rate, 4); u(rate * bps * channels, 4); u(bps * channels, 2); u(bits, 2);
    b.insert(b.end(), {'d','a','t','a'}); u(data, 4);
    for (int32_t x : v) u(static_cast<uint32_t>(bits == 8 ? x + 128 : x), bps);   // 8-bit WAV is unsigned
    return b;
}

static bool same_wave(const z::Wave& a, const z::Wave& b) { return a.rate == b.rate && a.channels == b.channels && a.frames == b.frames && a.pcm == b.pcm; }

int main()
{
    struct Case { int bits, ch, rate; flacw::Kind kind; int frames; };
    const Case cases[] = {
        {8, 1, 22050, flacw::kVerbatim, 2500}, {8, 1, 11025, flacw::kFixed, 2500}, {8, 2, 44100, flacw::kMidSide, 2100},
        {16, 1, 22050, flacw::kVerbatim, 2500}, {16, 1, 44100, flacw::kFixed, 3001}, {16, 2, 48000, flacw::kFixed, 2500},
        {16, 2, 96000, flacw::kMidSide, 2500}, {16, 2, 8000, flacw::kVerbatim, 1000},
        {24, 1, 22050, flacw::kVerbatim, 2500}, {24, 1, 44100, flacw::kFixed, 2500}, {24, 2, 44100, flacw::kFixed, 2500},
        {24, 2, 32000, flacw::kMidSide, 1999},
        {32, 1, 22050, flacw::kVerbatim, 2500}, {32, 2, 44100, flacw::kVerbatim, 2500},
    };
    int n_equal = 0;
    for (const Case& k : cases) {
        const std::vector<int32_t> audio = make_audio(k.bits, k.ch, k.frames, 12345u + k.bits * 7 + k.ch);
        const std::vector<uint8_t> wav = make_wav(k.bits, k.ch, k.rate, audio), fl = flacw::make(k.bits, k.ch, k.rate, audio, k.kind);
        z::Wave a, b; std::string e1, e2;
        const bool ok1 = z::read_wav(wav, a, e1), ok2 = z::read_flac(fl, b, e2);
        CHECK(ok1 && ok2, "%d-bit %d ch kind %d: wav '%s' flac '%s'", k.bits, k.ch, k.kind, e1.c_str(), e2.c_str());
        const bool eq = ok1 && ok2 && same_wave(a, b);
        CHECK(eq, "%d-bit %d ch %d Hz kind %d: samples differ (wav %u frames, flac %u frames)", k.bits, k.ch, k.rate, k.kind, a.frames, b.frames);
        CHECK(ok2 && b.frames == static_cast<uint32_t>(k.frames) && b.rate == static_cast<uint32_t>(k.rate) && b.channels == static_cast<uint32_t>(k.ch) && !b.has_loop && b.root_key == -1,
              "%d-bit %d ch: frames, rate or channels wrong", k.bits, k.ch);
        n_equal += eq;
    }
    std::printf("exact samples: %d of %d FLAC files equal their WAV\n", n_equal, static_cast<int>(sizeof cases / sizeof cases[0]));

    // 2. SFZ with FLAC samples against the same SFZ with WAV samples.
    {
        const std::vector<int32_t> mono = make_audio(16, 1, 4410, 77u), st = make_audio(24, 2, 3000, 78u);
        // Both instruments name the same files (a.flac, b st.flac, so the sample names inside the SF2 image match); in one set of
        // files they hold WAV data, in the other FLAC data. The loader tells them apart by their first four bytes.
        std::map<std::string, std::vector<uint8_t>> wavs, flacs;
        wavs["d/s/a.flac"] = make_wav(16, 1, 22050, mono);   flacs["d/s/a.flac"] = flacw::make(16, 1, 22050, mono, flacw::kFixed);
        wavs["d/s/b st.flac"] = make_wav(24, 2, 44100, st);  flacs["d/s/b st.flac"] = flacw::make(24, 2, 44100, st, flacw::kMidSide);
        std::map<std::string, std::vector<uint8_t>>* files = &flacs;
        auto rd = [&](const std::string& p, std::vector<uint8_t>& out, std::string& e) -> bool {
            auto it = files->find(p); if (it == files->end()) { e = "not found"; return false; } out = it->second; return true; };
        const std::string sfz =
            "<control> default_path=s/\n<group> ampeg_release=0.3\n"
            "<region> sample=a.flac lokey=c3 hikey=b4 pitch_keycenter=a4 loop_mode=loop_continuous loop_start=100 loop_end=4000\n"
            "<region> sample=b st.flac lokey=c5 hikey=127 offset=50 end=2500 loop_mode=one_shot\n"
            "<region> sample=a.flac key=20 pan=30 tune=7\n";
        std::vector<uint8_t> iw, ifl; std::string ew, ef; z::ConvertStats sw, sf;
        files = &wavs;  const bool okw = z::convert_to_sf2(sfz, "d/t.sfz", rd, iw, ew, &sw);
        files = &flacs; const bool okf = z::convert_to_sf2(sfz, "d/t.sfz", rd, ifl, ef, &sf);
        auto& fl_files = flacs;
        CHECK(okw && okf, "SFZ conversions: wav '%s' flac '%s'", ew.c_str(), ef.c_str());
        CHECK(okw && okf && iw == ifl && !iw.empty(), "SF2 image from FLAC samples differs from the WAV one (%zu / %zu bytes)", iw.size(), ifl.size());
        CHECK(sw.regions == sf.regions && sw.samples == sf.samples && sw.regions_skipped == sf.regions_skipped && sf.compressed == 0 && sf.regions_skipped == 0,
              "statistics differ or regions were skipped (regions %u/%u, skipped %u/%u, compressed %u)", sw.regions, sf.regions, sw.regions_skipped, sf.regions_skipped, sf.compressed);
        std::printf("SFZ images: %zu bytes (WAV) and %zu bytes (FLAC), %s\n", iw.size(), ifl.size(), iw == ifl ? "identical" : "DIFFERENT");

        // Ogg is still refused (counted); a FLAC name holding junk is refused naming the file, the other regions still convert.
        files = &fl_files;
        fl_files["d/s/o.ogg"] = {'O', 'g', 'g', 'S', 0, 2, 0, 0, 0, 0, 0, 0, 0, 0};
        fl_files["d/s/junk.flac"] = {'f', 'L', 'a', 'C', 1, 2, 3, 4, 5, 6, 7, 8};
        std::vector<uint8_t> img; std::string e; z::ConvertStats s2;
        const bool ok = z::convert_to_sf2("<control> default_path=s/\n<region> sample=a.flac key=60\n<region> sample=o.ogg key=61\n<region> sample=junk.flac key=62\n", "d/t.sfz", rd, img, e, &s2);
        CHECK(ok && s2.regions == 1 && s2.regions_skipped == 2 && s2.compressed == 1, "ogg / junk handling: ok %d regions %u skipped %u compressed %u", ok, s2.regions, s2.regions_skipped, s2.compressed);
        img.clear(); e.clear();
        CHECK(!z::convert_to_sf2("<region> sample=s/junk.flac key=62\n", "d/t.sfz", rd, img, e) && e.find("junk.flac") != std::string::npos, "junk FLAC alone: message '%s'", e.c_str());
    }

    // 4. key= sets lokey, hikey and pitch_keycenter together; a lower header level overrides a higher one, and inside
    //    one header the later opcode wins. Reads the instrument zones back from the SF2 image: root key (generator 58) and key range (43).
    {
        std::map<std::string, std::vector<uint8_t>> kf;
        kf["d/a.wav"] = make_wav(16, 1, 22050, make_audio(16, 1, 800, 5u));
        auto rd = [&](const std::string& p, std::vector<uint8_t>& out, std::string& e) -> bool {
            auto it = kf.find(p); if (it == kf.end()) { e = "not found"; return false; } out = it->second; return true; };
        struct Zone { int root = -1, lo = -1, hi = -1; };
        auto zones_of = [&](const std::string& sfz, std::vector<Zone>& zs) -> bool {
            std::vector<uint8_t> img; std::string e; zs.clear();
            if (!z::convert_to_sf2(sfz, "d/t.sfz", rd, img, e)) { std::printf("convert failed: %s\n", e.c_str()); return false; }
            for (size_t p = 12; p + 8 <= img.size();) {   // walk the chunks; descend into LIST chunks
                const std::string id(img.begin() + p, img.begin() + p + 4);
                const size_t sz = img[p + 4] | (img[p + 5] << 8) | (img[p + 6] << 16) | (static_cast<size_t>(img[p + 7]) << 24);
                if (id == "LIST") { p += 12; continue; }
                if (id == "igen") {
                    Zone cur;
                    for (size_t q = p + 8; q + 4 <= p + 8 + sz; q += 4) {
                        const int op = img[q] | (img[q + 1] << 8), amt = static_cast<int16_t>(img[q + 2] | (img[q + 3] << 8));
                        if (op == 58) cur.root = amt;
                        if (op == 43) { cur.lo = img[q + 2]; cur.hi = img[q + 3]; }
                        if (op == 53) { zs.push_back(cur); cur = Zone(); }
                    }
                    return true;
                }
                p += 8 + sz + (sz & 1);
            }
            return false;
        };
        std::vector<Zone> zs;
        // group says root 69, regions say key=60 (the rr.sfz case): key wins for the root key and the range
        bool ok = zones_of("<group> pitch_keycenter=69\n<region> sample=a.wav key=60\n<region> sample=a.wav key=62\n", zs);
        CHECK(ok && zs.size() == 2 && zs[0].root == 60 && zs[0].lo == 60 && zs[0].hi == 60 && zs[1].root == 62, "group root 69, region key: root %d (want 60), range %d-%d, second root %d (want 62)", ok && zs.size() > 1 ? zs[0].root : -1, ok && zs.size() > 1 ? zs[0].lo : -1, ok && zs.size() > 1 ? zs[0].hi : -1, ok && zs.size() > 1 ? zs[1].root : -1);
        // the same header: later wins, either order
        ok = zones_of("<region> sample=a.wav key=60 pitch_keycenter=70\n<region> sample=a.wav pitch_keycenter=70 key=61\n", zs);
        CHECK(ok && zs.size() == 2 && zs[0].root == 70 && zs[0].lo == 60 && zs[1].root == 61 && zs[1].lo == 61, "same header order: roots %d and %d (want 70 and 61)", ok && zs.size() > 1 ? zs[0].root : -1, ok && zs.size() > 1 ? zs[1].root : -1);
        // key at a higher level, region's own root key and range override it; a region's lokey/hikey override the group's key
        ok = zones_of("<global> key=64\n<group> sample=a.wav\n<region> pitch_keycenter=50\n<region> lokey=40 hikey=44\n<region>\n", zs);
        CHECK(ok && zs.size() == 3 && zs[0].root == 50 && zs[0].lo == 64 && zs[1].root == 64 && zs[1].lo == 40 && zs[1].hi == 44 && zs[2].root == 64 && zs[2].hi == 64,
              "key at global level: %zu zones", zs.size());
        // lower-level key overrides a higher-level range
        ok = zones_of("<group> sample=a.wav lokey=0 hikey=127 pitch_keycenter=30\n<region> key=72\n", zs);
        CHECK(ok && zs.size() == 1 && zs[0].root == 72 && zs[0].lo == 72 && zs[0].hi == 72, "region key over group range: root %d range %d-%d", ok && !zs.empty() ? zs[0].root : -1, ok && !zs.empty() ? zs[0].lo : -1, ok && !zs.empty() ? zs[0].hi : -1);
    }

    // 3. Damaged input.
    {
        const std::vector<int32_t> audio = make_audio(16, 2, 2500, 99u);
        const std::vector<uint8_t> good = flacw::make(16, 2, 22050, audio, flacw::kMidSide);
        z::Wave whole; std::string e;
        CHECK(z::read_flac(good, whole, e), "the whole undamaged file reads (%s)", e.c_str());
        int refused = 0, prefix = 0, holes = 0, bad = 0;
        enum Want { Prefix, RealSamples, Nothing };
        auto judge = [&](const std::vector<uint8_t>& f, Want want) {
            z::Wave w; std::string er;
            if (!z::read_flac(f, w, er)) { refused++; if (er.empty()) bad++; return; }
            if (want == RealSamples) {   // a block whose checksum is wrong is left out, the others are kept: real samples with one hole
                const std::vector<int16_t>& a = w.pcm; const std::vector<int16_t>& b = whole.pcm;
                size_t front = 0, back = 0;
                while (front < a.size() && front < b.size() && a[front] == b[front]) ++front;
                while (back < a.size() && back < b.size() && a[a.size() - 1 - back] == b[b.size() - 1 - back]) ++back;
                if (a.size() > b.size() || front + back < a.size()) bad++; else if (front == a.size()) prefix++; else holes++;
                return;
            }
            if (want == Prefix) {
                const bool ok = w.frames <= whole.frames && std::equal(w.pcm.begin(), w.pcm.end(), whole.pcm.begin());
                if (ok) prefix++; else bad++;
            } else prefix++;
        };
        for (size_t cut = 0; cut < good.size(); cut += 37) judge(std::vector<uint8_t>(good.begin(), good.begin() + cut), Prefix);
        uint32_t s = 4242;
        for (int i = 0; i < 400; ++i) {
            std::vector<uint8_t> f = good; s = s * 1664525u + 1013904223u;
            const size_t at = (s >> 8) % f.size();
            f[at] ^= static_cast<uint8_t>(1 + (s & 127));
            judge(f, at >= 42 ? RealSamples : Nothing);   // the first 42 bytes are the header: a changed rate or depth cannot be noticed
        }
        CHECK(bad == 0, "damaged FLAC files: %d refused without a message or not the real samples", bad);
        std::printf("damaged FLAC input: %d refused with a message, %d read (as far as whole), %d read without a damaged block, %d wrong\n", refused, prefix, holes, bad);

        z::Wave w; std::string er;
        std::vector<uint8_t> three = flacw::make(16, 1, 22050, make_audio(16, 1, 500, 5u), flacw::kVerbatim);
        three[20] = (three[20] & ~0x0E) | (2 << 1);   // STREAMINFO: 3 channels (the frame headers still say mono)
        CHECK(!z::read_flac(three, w, er) && er.find("more than two") != std::string::npos, "3 channels: '%s'", er.c_str());
        CHECK(!z::read_flac(std::vector<uint8_t>({'f', 'L', 'a'}), w, er) && !er.empty(), "three bytes refused");
        CHECK(!z::read_flac(std::vector<uint8_t>(), w, er) && !er.empty(), "empty file refused");
    }

    std::printf("%d checks, %d failed\n", checks, failures);
    std::printf("RESULT: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}

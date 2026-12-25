// midibn-fm-shadow-test: the channel state an FM sample-rate change replays into the fresh engine
// (FmChannelShadow). Checks: every SysEx place and every RPN/NRPN the song set is kept, however many; a repeated write to the same
// place replaces the earlier one (the list does not grow); the replay keeps the song's order (a SysEx after a program change, a bank
// select after it); a mode message no longer empties the list; the panic is recorded. Prints "fm-shadow: N checks, M failed"; exit 0 =
// all passed.
#include "fm_channel_shadow.h"
#include <cstdio>
#include <vector>

static int checks = 0, failed = 0;
static void check(bool ok, const char* what) { checks++; if (!ok) { failed++; std::printf("FAIL: %s\n", what); } }

int main()
{
    using midibn::synths::FmChannelShadow;
    FmChannelShadow s;
    std::vector<std::vector<unsigned char>> out;
    auto take = [&](const unsigned char* m, size_t len) { out.push_back(std::vector<unsigned char>(m, m + len)); };
    auto at = [&](std::vector<unsigned char> v) { for (size_t i = 0; i < out.size(); i++) if (out[i] == v) return static_cast<long>(i); return -1L; };

    // a GS Reset, then 300 SysEx of 1,000 bytes each with 128 different contents (a repeat replaces the earlier copy)
    const unsigned char gs[11] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    s.see(gs, sizeof gs);
    for (int k = 0; k < 300; k++) {
        std::vector<unsigned char> x(1000, static_cast<unsigned char>(k & 0x7F));
        x[0] = 0xF0; x[1] = 0x7D; x[999] = 0xF7;
        s.see(x.data(), x.size());
    }
    // channel 1: 200 different NRPNs, each with data (past the former 64-parameter cap), then RPN 0 = 12
    for (int k = 0; k < 200; k++) {
        const unsigned char a[3] = { 0xB0, 99, static_cast<unsigned char>(k >> 7) }, b[3] = { 0xB0, 98, static_cast<unsigned char>(k & 0x7F) };
        const unsigned char d[3] = { 0xB0, 6, static_cast<unsigned char>(k % 100) };
        s.see(a, 3); s.see(b, 3); s.see(d, 3);
    }
    const unsigned char r[3][3] = { { 0xB0, 101, 0 }, { 0xB0, 100, 0 }, { 0xB0, 6, 12 } };
    for (int k = 0; k < 3; k++) s.see(r[k], 3);
    s.replay(take);

    size_t sx = 0, bytes = 0, nrpn = 0;
    bool seen[200] = {};
    bool order = true;
    for (size_t i = 0; i < out.size(); i++) {
        if (out[i][0] != 0xF0) continue;
        if (sx == 0) order = order && out[i].size() == sizeof gs;
        else order = order && out[i].size() == 1000 && out[i][2] == static_cast<unsigned char>((172 + sx - 1) & 0x7F);   // by last copy
        sx++; bytes += out[i].size();
    }
    for (size_t i = 0; i + 2 < out.size(); i++)
        if (out[i].size() == 3 && out[i][0] == 0xB0 && out[i][1] == 99 && out[i + 1][1] == 98 && out[i + 2][1] == 6) {
            const int k = out[i][2] << 7 | out[i + 1][2];   // each one's own data, once; the data itself was not looked at
            if (k < 200 && !seen[k] && out[i + 2][2] == k % 100) { seen[k] = true; nrpn++; }
        }
    check(sx == 129 && bytes == 11 + 128000 && s.sysex_kept() == 129, "every SysEx content is kept once (129 messages, 128,011 bytes)");
    check(order, "the SysEx come back in the order of their last copy");
    check(nrpn == 200, "all 200 NRPNs are replayed with their data");
    bool rpn = false;
    for (size_t i = 0; i + 2 < out.size(); i++)
        if (out[i][1] == 101 && out[i][2] == 0 && out[i + 1][1] == 100 && out[i + 1][2] == 0 && out[i + 2][1] == 6 && out[i + 2][2] == 12) rpn = true;
    check(rpn, "RPN 0 (bend range) = 12 is replayed");

    // a mode message is replayed at its place; the earlier state stays before it (the engine decides whether it resets)
    const unsigned char gm[6] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    s.see(gm, sizeof gm);
    out.clear();
    s.replay(take);
    check(out.size() > 1 && out.back() == std::vector<unsigned char>(gm, gm + 6), "a GM On comes back last, after the state set before it");

    // the song's order: a program change, then an XG part SysEx, then a bank select (for a later program change)
    s.clear();
    const unsigned char pc[2] = { 0xC5, 0x10 }, xg[9] = { 0xF0, 0x43, 0x10, 0x4C, 0x08, 0x05, 0x07, 0x01, 0xF7 }, bank[3] = { 0xB5, 0, 3 };
    s.see(pc, 2); s.see(xg, 9); s.see(bank, 3);
    out.clear();
    s.replay(take);
    check(at({ 0xC5, 0x10 }) == 0 && at(std::vector<unsigned char>(xg, xg + 9)) == 1 && at({ 0xB5, 0, 3 }) == 2, "program, part SysEx and bank select come back in the song's order");

    // 10,000 writes to one XG address (a parameter sweep) and 10,000 GS display texts: one entry each, the newest value
    for (int k = 0; k < 10000; k++) {
        const unsigned char sweep[9] = { 0xF0, 0x43, 0x10, 0x4C, 0x08, 0x05, 0x0B, static_cast<unsigned char>(k & 0x7F), 0xF7 };
        s.see(sweep, 9);
        unsigned char txt[14] = { 0xF0, 0x41, 0x10, 0x45, 0x12, 0x10, 0x00, 0x00, 'a', 'b', 'c', static_cast<unsigned char>(k & 0x7F), 0x00, 0xF7 };
        s.see(txt, 14);
    }
    check(s.sysex_kept() == 3, "repeated writes to one place replace the earlier one (3 places kept)");
    out.clear();
    s.replay(take);
    check(at({ 0xF0, 0x43, 0x10, 0x4C, 0x08, 0x05, 0x0B, static_cast<unsigned char>(9999 & 0x7F), 0xF7 }) >= 0, "the newest value of the swept address is kept");

    // ordinary controllers, bend and pressure (checked nowhere before): the newest value, once, on its own channel
    {
        FmChannelShadow t;
        const unsigned char in[7][3] = { { 0xB1, 7, 30 }, { 0xE1, 1, 2 }, { 0xD1, 9, 0 }, { 0xB1, 7, 90 }, { 0xE1, 5, 70 }, { 0xD1, 44, 0 }, { 0xB2, 7, 31 } };
        for (int k = 0; k < 7; k++) t.see(in[k], in[k][0] == 0xD1 ? 2u : 3u);
        out.clear();
        t.replay(take);
        int vol = 0, bend = 0, press = 0;
        for (size_t i = 0; i < out.size(); i++) { vol += out[i][0] == 0xB1 && out[i][1] == 7; bend += out[i][0] == 0xE1; press += out[i][0] == 0xD1; }
        check(vol == 1 && bend == 1 && press == 1 && at({ 0xB1, 7, 90 }) >= 0 && at({ 0xE1, 5, 70 }) >= 0 && at({ 0xD1, 44 }) >= 0 && at({ 0xB2, 7, 31 }) >= 0,
            "the newest volume, bend and pressure come back once, on their channel");
    }

    // the panic (Stop, seek): the sustain pedal held before it is not put back
    const unsigned char sus[3] = { 0xB4, 64, 127 };
    s.see(sus, 3);
    s.see_panic();
    out.clear();
    s.replay(take);
    check(at({ 0xB4, 64, 127 }) < 0 && at({ 0xB4, 64, 0 }) >= 0, "after a panic the sustain pedal comes back released");

    std::printf("fm-shadow: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}

// the 16 channels' state as the song set it (programs, bank select, controllers, RPN/NRPN data, pitch bend, channel
// pressure) and the SysEx it sent, kept by the FM output's sound thread as it gives messages to the engine. A sample-rate change
// restarts the engine (fmsynth_shutdown + fmsynth_init: everything back to its start), so the output replays this into the new engine
// before anything else: the song plays on with the right instruments. Header-only, no Windows, no engine calls (replay hands the
// messages to a function), so the Windows 98 port and the tests can share it.
//
// every kept value carries the number of the message that last set it, and the replay gives them in that order, so a
// SysEx sent after a program change (or a bank select sent after it) comes back after it, as the song had it (review R1, N1). A mode
// SysEx (GM On / Off, GS Reset, XG System On) no longer empties the list: it is replayed at its place and the engine decides, as it
// did the first time, whether it resets (this engine ignores GS and XG messages; it acts on GM On / Off only in some states). SysEx are
// kept as the newest per GS/XG parameter address and length, per universal message type, and otherwise per identical message (a later
// write to the same place replaces the earlier one, which rebuilds the same engine state: nothing the song plays is dropped, review R3).
// So the list never grows past one entry per distinct place, and a repeated write reuses its memory (no allocation on the sound
// thread). The panic of Stop and seek is recorded too (see_panic, review B1).
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace midibn {
namespace synths {

class FmChannelShadow {
public:
    FmChannelShadow() { sx_.reserve(256); sx_index_.reserve(256); clear(); }

    void clear()
    {
        for (int c = 0; c < 16; c++) clear_channel(c);
        sx_.clear();
        sx_index_.clear();
        seq_ = pick_seq_ = 0;
    }

    // the user picked the parts' bank now (the sounds when General MIDI mode is off)
    void see_pick() { pick_seq_ = ++seq_; }

    // one message as given to the engine (status byte first; SysEx whole, F0 .. F7)
    void see(const uint8_t* m, size_t len)
    {
        if (len == 0) return;
        const uint8_t st = m[0];
        ++seq_;
        if (st == 0xF0) { sysex(m, len); return; }
        if (st < 0x80 || st >= 0xF0) return;
        Ch& ch = ch_[st & 0x0F];
        const uint8_t d1 = len > 1 ? static_cast<uint8_t>(m[1] & 0x7F) : 0;
        const uint8_t d2 = len > 2 ? static_cast<uint8_t>(m[2] & 0x7F) : 0;
        switch (st & 0xF0) {
        case 0xC0: ch.program = d1; ch.program_seq = seq_; ch.prog_bank[0] = ch.cc[0]; ch.prog_bank[1] = ch.cc[32]; break;
        case 0xD0: ch.pressure = d1; ch.pressure_seq = seq_; break;
        case 0xE0: ch.bend = static_cast<int16_t>(d1 | (d2 << 7)); ch.bend_seq = seq_; break;
        case 0xB0: control(ch, d1, d2); break;
        default: break;   // notes and key pressure: not kept (the notes sounding at a change stop)
        }
    }

    // the engine's panic (fmsynth_panic / push_panic_locked): on every channel all sound off, Reset All Controllers, sustain off
    void see_panic()
    {
        for (int c = 0; c < 16; c++) {
            const uint8_t st = static_cast<uint8_t>(0xB0 | c);
            const uint8_t a[3] = { st, 120, 0 }, b[3] = { st, 121, 0 }, s[3] = { st, 64, 0 };
            see(a, 3); see(b, 3); see(s, 3);
        }
    }

    // how many SysEx places are kept (tests)
    size_t sysex_kept() const { return sx_.size(); }

    // the messages that put a fresh engine where the song had it, in the order the song last set each; give(bytes, length)
    template <class F> void replay(F give) const { replay_picked(give, [](int, int) { return false; }); }

    // the same, but a program set before the last see_pick() is first offered to row(channel, program); true = taken
    // there (nothing is sent for it), false = sent as a message like the rest
    template <class F, class R> void replay_picked(F give, R row) const
    {
        struct Item { uint64_t seq; uint8_t type, ch; uint32_t idx; };
        std::vector<Item> items;
        for (size_t i = 0; i < sx_.size(); i++) { Item it = { sx_[i].seq, 0, 0, static_cast<uint32_t>(i) }; items.push_back(it); }
        for (int c = 0; c < 16; c++) {
            const Ch& ch = ch_[c];
            const uint8_t cu = static_cast<uint8_t>(c);
            for (int n = 0; n < 120; n++) if (ch.cc[n] >= 0) { Item it = { ch.cc_seq[n], 1, cu, static_cast<uint32_t>(n) }; items.push_back(it); }
            if (ch.program >= 0) { Item it = { ch.program_seq, 2, cu, 0 }; items.push_back(it); }
            if (ch.pressure >= 0) { Item it = { ch.pressure_seq, 3, cu, 0 }; items.push_back(it); }
            if (ch.bend >= 0) { Item it = { ch.bend_seq, 4, cu, 0 }; items.push_back(it); }
            for (size_t k = 0; k < ch.params.size(); k++) { Item it = { ch.params[k].seq, 5, cu, static_cast<uint32_t>(k) }; items.push_back(it); }
            if (ch.mode == 126) { Item it = { ch.mode_seq, 7, cu, 0 }; items.push_back(it); }   // poly (127) is how a channel starts
            if (ch.sel_seq != 0) { Item it = { ch.sel_seq, 6, cu, 0 }; items.push_back(it); }
        }
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.seq < b.seq; });
        for (size_t i = 0; i < items.size(); i++) {
            const Item& it = items[i];
            if (it.type == 0) { const std::vector<uint8_t>& b = sx_[it.idx].bytes; give(b.data(), b.size()); continue; }
            const Ch& ch = ch_[it.ch];
            const uint8_t cc = static_cast<uint8_t>(0xB0 | it.ch);
            auto ctl = [&](uint8_t n, uint8_t v) { const uint8_t b[3] = { cc, n, v }; give(b, 3); };
            switch (it.type) {
            case 1: ctl(static_cast<uint8_t>(it.idx), static_cast<uint8_t>(ch.cc[it.idx])); break;
            case 7: ctl(126, static_cast<uint8_t>(ch.mode_value)); break;
            case 2: {
                if (ch.program_seq < pick_seq_ && row(static_cast<int>(it.ch), static_cast<int>(ch.program))) break;
                // a bank select sent after the program change is for a later program: this one comes back with its own bank
                if (ch.prog_bank[0] >= 0 && ch.cc_seq[0] > ch.program_seq) ctl(0, static_cast<uint8_t>(ch.prog_bank[0]));
                if (ch.prog_bank[1] >= 0 && ch.cc_seq[32] > ch.program_seq) ctl(32, static_cast<uint8_t>(ch.prog_bank[1]));
                const uint8_t b[2] = { static_cast<uint8_t>(0xC0 | it.ch), static_cast<uint8_t>(ch.program) };
                give(b, 2);
                break;
            }
            case 3: { const uint8_t b[2] = { static_cast<uint8_t>(0xD0 | it.ch), static_cast<uint8_t>(ch.pressure) }; give(b, 2); break; }
            case 4: { const uint8_t b[3] = { static_cast<uint8_t>(0xE0 | it.ch), static_cast<uint8_t>(ch.bend & 0x7F), static_cast<uint8_t>(ch.bend >> 7) }; give(b, 3); break; }
            case 5: {
                const Param& p = ch.params[it.idx];
                ctl(p.nrpn ? 99 : 101, p.msb); ctl(p.nrpn ? 98 : 100, p.lsb);
                if (p.data_msb >= 0) ctl(6, static_cast<uint8_t>(p.data_msb));
                if (p.data_lsb >= 0) ctl(38, static_cast<uint8_t>(p.data_lsb));
                break;
            }
            default:   // the selection the song left (null if none)
                if (ch.sel_msb < 0 && ch.sel_lsb < 0) { ctl(101, 127); ctl(100, 127); break; }
                if (ch.sel_msb >= 0) ctl(ch.sel_nrpn ? 99 : 101, static_cast<uint8_t>(ch.sel_msb));
                if (ch.sel_lsb >= 0) ctl(ch.sel_nrpn ? 98 : 100, static_cast<uint8_t>(ch.sel_lsb));
                break;
            }
        }
    }

    static bool is_mode_sysex(const uint8_t* m, size_t len)
    {
        if (len == 6 && m[1] == 0x7E && m[3] == 0x09 && (m[4] == 0x01 || m[4] == 0x02 || m[4] == 0x03)) return true;   // GM On / Off / GM2 On
        if (len == 11 && m[1] == 0x41 && m[3] == 0x42 && m[4] == 0x12 && m[5] == 0x40 && m[6] == 0x00 && m[7] == 0x7F) return true;   // GS Reset
        if (len == 9 && m[1] == 0x43 && (m[2] & 0xF0) == 0x10 && m[3] == 0x4C && m[4] == 0 && m[5] == 0 && m[6] == 0x7E) return true;   // XG System On
        return false;
    }

    // the bytes that name the place a SysEx writes (with its length): GS/Roland data set (F0 41 dev model 12 a1 a2 a3), XG/Yamaha
    // parameter change (F0 43 1n model a1 a2 a3), a universal message (F0 7E/7F dev sub1 sub2); any other: the whole message
    static size_t key_bytes(const uint8_t* m, size_t len)
    {
        if (len >= 10 && m[1] == 0x41 && m[4] == 0x12) return 8;
        if (len >= 8 && m[1] == 0x43 && (m[2] & 0xF0) == 0x10) return 7;
        if (m[1] == 0x7E || m[1] == 0x7F) return len < 5 ? len : 5;
        return len;
    }

private:
    struct Param { bool nrpn; uint8_t msb, lsb; int16_t data_msb, data_lsb; uint64_t seq; };
    struct Ch {
        int16_t cc[128];
        uint64_t cc_seq[128];
        int16_t program, pressure, bend;
        int16_t prog_bank[2];       // controllers 0 and 32 as they stood at the program change (-1 = never set)
        int16_t mode, mode_value;   // the last mono (126) or poly (127) message, -1 = none
        uint64_t mode_seq;
        uint64_t program_seq, pressure_seq, bend_seq;
        bool sel_nrpn;
        int16_t sel_msb, sel_lsb;   // -1 = no parameter selected
        uint64_t sel_seq;           // 0 = the song never selected one
        std::vector<Param> params;
        std::unordered_map<uint32_t, size_t> index;   // parameter (nrpn << 16 | msb << 8 | lsb) -> its place in params
    };
    struct Sx { uint64_t seq; size_t key; std::vector<uint8_t> bytes; };
    Ch ch_[16];
    std::vector<Sx> sx_;
    std::unordered_multimap<uint64_t, size_t> sx_index_;   // hash of (place bytes, length) -> its entry in sx_
    uint64_t seq_ = 0, pick_seq_ = 0;

    void sysex(const uint8_t* m, size_t len)
    {
        const size_t k = key_bytes(m, len);
        uint64_t h = 1469598103934665603ull ^ static_cast<uint64_t>(len);   // FNV-1a over the place bytes, seeded with the length
        for (size_t i = 0; i < k; i++) { h ^= m[i]; h *= 1099511628211ull; }
        auto range = sx_index_.equal_range(h);
        for (auto it = range.first; it != range.second; ++it) {
            Sx& e = sx_[it->second];
            if (e.key == k && e.bytes.size() == len && std::memcmp(e.bytes.data(), m, k) == 0) {
                e.bytes.assign(m, m + len);   // the same length: the memory is reused
                e.seq = seq_;
                return;
            }
        }
        Sx e;
        e.seq = seq_;
        e.key = k;
        e.bytes.assign(m, m + len);
        sx_index_.emplace(h, sx_.size());
        sx_.push_back(std::move(e));
    }
    void clear_channel(int c)
    {
        Ch& ch = ch_[c];
        for (int n = 0; n < 128; n++) { ch.cc[n] = -1; ch.cc_seq[n] = 0; }
        ch.program = ch.pressure = ch.bend = -1;
        ch.prog_bank[0] = ch.prog_bank[1] = ch.mode = ch.mode_value = -1;
        ch.mode_seq = 0;
        ch.program_seq = ch.pressure_seq = ch.bend_seq = 0;
        ch.sel_nrpn = false;
        ch.sel_msb = ch.sel_lsb = -1;
        ch.sel_seq = 0;
        ch.params.clear();
        ch.index.clear();
    }
    void control(Ch& ch, uint8_t n, uint8_t v)
    {
        if (n >= 120) {
            if (n == 126 || n == 127) { ch.mode = n; ch.mode_value = v; ch.mode_seq = seq_; }   // a mono channel stays mono
            if (n == 121) {   // Reset All Controllers (General MIDI): these go back to their start values
                static const uint8_t reset[] = { 1, 2, 4, 11, 64, 65, 66, 67, 68, 69 };
                for (size_t k = 0; k < sizeof reset; k++) ch.cc[reset[k]] = -1;
                ch.bend = ch.pressure = -1;
                if (ch.sel_msb >= 0 || ch.sel_lsb >= 0) { ch.sel_msb = ch.sel_lsb = -1; ch.sel_seq = seq_; }   // null, at this place
            }
            return;
        }
        if (n == 101 || n == 100) { if (ch.sel_nrpn) ch.sel_msb = ch.sel_lsb = -1; ch.sel_nrpn = false; (n == 101 ? ch.sel_msb : ch.sel_lsb) = v; ch.sel_seq = seq_; return; }
        if (n == 99 || n == 98) { if (!ch.sel_nrpn) ch.sel_msb = ch.sel_lsb = -1; ch.sel_nrpn = true; (n == 99 ? ch.sel_msb : ch.sel_lsb) = v; ch.sel_seq = seq_; return; }
        if (n == 6 || n == 38) {
            if (ch.sel_msb < 0 || ch.sel_lsb < 0 || (ch.sel_msb == 127 && ch.sel_lsb == 127)) return;   // no parameter selected
            // every parameter the song set is kept (at most 2 x 128 x 128 per channel, one entry each), at the place last set
            const uint32_t key = (ch.sel_nrpn ? 0x10000u : 0u) | static_cast<uint32_t>(ch.sel_msb) << 8 | static_cast<uint32_t>(ch.sel_lsb);
            std::unordered_map<uint32_t, size_t>::const_iterator it = ch.index.find(key);
            Param* p = nullptr;
            if (it != ch.index.end()) p = &ch.params[it->second];
            else {
                Param np = { ch.sel_nrpn, static_cast<uint8_t>(ch.sel_msb), static_cast<uint8_t>(ch.sel_lsb), -1, -1, 0 };
                ch.index.emplace(key, ch.params.size());
                ch.params.push_back(np);
                p = &ch.params.back();
            }
            (n == 6 ? p->data_msb : p->data_lsb) = v;
            p->seq = seq_;
            return;
        }
        if (n == 96 || n == 97) return;   // data increment / decrement: not kept
        ch.cc[n] = v;
        ch.cc_seq[n] = seq_;
    }
};

} // namespace synths
} // namespace midibn

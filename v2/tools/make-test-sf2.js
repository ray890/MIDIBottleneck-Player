// test data for the SF2 support of the built-in synthesizer (Sonivox). Node only (no Python on the build PC).
//
//   node make-test-sf2.js write <folder>        writes into <folder>:
//       test.sf2    small soundfont: preset 0 "Sine" (a 441 Hz sine recorded at 22,050 Hz, 50 samples per period, looped
//                   over 40 whole periods, root key 69 with -4 cents correction, so key 69 sounds at 440 Hz and key 81 at 880 Hz),
//                   preset 1 "Noise" (a decaying noise burst, exclusive class 1), drum preset (bank 128) with a preset global zone,
//                   an instrument global zone with one kept modulator (mod wheel -> vibrato) and one ignored one.
//       full.sf2    the same two samples behind 128 melodic presets (4 key splits each) and a drum kit: for speed tests.
//       pitch.mid   key 81 on channel 1 for 1 s, then a noise note, then a drum note.
//       dense.mid   16 channels, chords of 6 notes on every beat for 20 s, programs 0..127 across the channels.
//   node make-test-sf2.js analyze <file.wav> <from_s> <to_s>
//       prints the WAV's length, peak, and the left channel's pitch from zero crossings in the window.
'use strict';
const fs = require('fs');
const path = require('path');

function chunk(id, body) {
    const pad = body.length & 1 ? Buffer.alloc(1) : Buffer.alloc(0);
    const h = Buffer.alloc(8); h.write(id, 0, 'latin1'); h.writeUInt32LE(body.length, 4);
    return Buffer.concat([h, body, pad]);
}
function list(type, parts) { return chunk('LIST', Buffer.concat([Buffer.from(type, 'latin1'), ...parts])); }
function name20(s) { const b = Buffer.alloc(20); b.write(s.slice(0, 19), 0, 'latin1'); return b; }
function rec(fields) {   // [[bytes, value], ...]
    const parts = fields.map(([n, v]) => {
        if (Buffer.isBuffer(v)) return v;
        const b = Buffer.alloc(n);
        if (n === 1) b.writeInt8(v); else if (n === 2) (v < 0 ? b.writeInt16LE(v) : b.writeUInt16LE(v)); else b.writeUInt32LE(v >>> 0);
        return b;
    });
    return Buffer.concat(parts);
}
const gen = (op, amount) => rec([[2, op], [2, amount]]);
const genRange = (op, lo, hi) => Buffer.from([op & 255, op >> 8, lo, hi]);
const mod = (src, dst, amt, amtSrc, trans) => rec([[2, src], [2, dst], [2, amt], [2, amtSrc], [2, trans]]);

// Samples: sine (4000 frames, loop 1000..3000) + 46 zeros, noise (2000 frames) + 46 zeros.
function samples() {
    const s = new Int16Array(4000 + 46 + 2000 + 46);
    for (let i = 0; i < 4000; i++) s[i] = Math.round(16000 * Math.sin(2 * Math.PI * i / 50));
    let seed = 12345;
    for (let i = 0; i < 2000; i++) {
        seed = (seed * 1103515245 + 12345) >>> 0;
        s[4046 + i] = Math.round(((seed >>> 16) / 32768 - 1) * 20000 * Math.exp(-i / 400));
    }
    return Buffer.from(s.buffer);
}
const SHDR = Buffer.concat([
    rec([[0, name20('sine')], [4, 0], [4, 4000], [4, 1000], [4, 3000], [4, 22050], [1, 69], [1, -4], [2, 0], [2, 1]]),
    rec([[0, name20('noise')], [4, 4046], [4, 6046], [4, 4046], [4, 4047], [4, 22050], [1, 60], [1, 0], [2, 0], [2, 1]]),
    rec([[0, name20('EOS')], [4, 0], [4, 0], [4, 0], [4, 0], [4, 0], [1, 0], [1, 0], [2, 0], [2, 0]])]);

// Instruments: 0 "Sine" (global zone: release + 2 modulators; zone: key range, loop, sample 0); 1 "Noise" (exclusive class 1).
function instruments() {
    const igen = [gen(38, -2400), genRange(43, 0, 127), gen(54, 1), gen(53, 0), gen(57, 1), gen(38, -3600), gen(53, 1), gen(0, 0)];
    const ibag = [[0, 0], [1, 2], [4, 2], [7, 2]].map(([g, m]) => rec([[2, g], [2, m]]));
    const imod = [mod(0x0081, 6, 30, 0, 0), mod(0x0102, 17, 100, 0, 0), mod(0, 0, 0, 0, 0)];
    const inst = [rec([[0, name20('Sine')], [2, 0]]), rec([[0, name20('Noise')], [2, 2]]), rec([[0, name20('EOI')], [2, 3]])];
    return { igen, ibag, imod, inst };
}
function pdtaList(phdr, pbag, pmod, pgen, I) {
    return list('pdta', [chunk('phdr', Buffer.concat(phdr)), chunk('pbag', Buffer.concat(pbag)), chunk('pmod', Buffer.concat(pmod)),
        chunk('pgen', Buffer.concat(pgen)), chunk('inst', Buffer.concat(I.inst)), chunk('ibag', Buffer.concat(I.ibag)),
        chunk('imod', Buffer.concat(I.imod)), chunk('igen', Buffer.concat(I.igen)), chunk('shdr', SHDR)]);
}
function sf2(pdta) {
    const info = list('INFO', [chunk('ifil', rec([[2, 2], [2, 1]])), chunk('INAM', Buffer.from('MIDIBN test\0', 'latin1'))]);
    const body = Buffer.concat([Buffer.from('sfbk', 'latin1'), info, list('sdta', [chunk('smpl', samples())]), pdta]);
    return chunk('RIFF', body);
}
const phdrRec = (n, prog, bank, bag) => rec([[0, name20(n)], [2, prog], [2, bank], [2, bag], [4, 0], [4, 0], [4, 0]]);

function smallSf2() {
    // presets: 0 Sine -> inst 0; 1 Noise -> inst 1; drums (bank 128) global zone (reverb 100) + inst 1
    const pgen = [gen(41, 0), gen(41, 1), gen(16, 100), gen(41, 1), gen(0, 0)];
    const pbag = [[0, 0], [1, 0], [2, 0], [3, 0], [4, 0]].map(([g, m]) => rec([[2, g], [2, m]]));
    const phdr = [phdrRec('Sine', 0, 0, 0), phdrRec('Noise', 1, 0, 1), phdrRec('Drums', 0, 128, 2), phdrRec('EOP', 0, 0, 4)];
    return sf2(pdtaList(phdr, pbag, [mod(0, 0, 0, 0, 0)], pgen, instruments()));
}
function fullSf2() {
    // 128 melodic presets, each 4 key splits alternating the two instruments with different tuning; one drum kit.
    const pgen = [], pbag = [], phdr = [];
    for (let p = 0; p <= 128; p++) {
        phdr.push(phdrRec(p < 128 ? 'P' + p : 'Kit', p < 128 ? p : 0, p < 128 ? 0 : 128, pbag.length));
        for (let z = 0; z < 4; z++) {
            pbag.push(rec([[2, pgen.length], [2, 0]]));
            pgen.push(genRange(43, z * 32, z * 32 + 31), gen(52, (p + z) % 50), gen(41, (p + z) % 2));
        }
    }
    phdr.push(phdrRec('EOP', 0, 0, pbag.length));
    pbag.push(rec([[2, pgen.length], [2, 0]]));
    pgen.push(gen(0, 0));
    return sf2(pdtaList(phdr, pbag, [mod(0, 0, 0, 0, 0)], pgen, instruments()));
}

function vlq(n) { const out = [n & 127]; while ((n >>= 7) > 0) out.unshift((n & 127) | 128); return out; }
function midi(events, division) {   // events: [tick, bytes[]]
    events.sort((a, b) => a[0] - b[0] || a[2] - b[2]);
    let last = 0; const data = [];
    for (const [t, b] of events) { data.push(...vlq(t - last), ...b); last = t; }
    data.push(0, 0xff, 0x2f, 0);
    const hdr = Buffer.alloc(14); hdr.write('MThd', 0, 'latin1'); hdr.writeUInt32BE(6, 4); hdr.writeUInt16BE(0, 8); hdr.writeUInt16BE(1, 10); hdr.writeUInt16BE(division, 12);
    const trk = Buffer.alloc(8); trk.write('MTrk', 0, 'latin1'); trk.writeUInt32BE(data.length, 4);
    return Buffer.concat([hdr, trk, Buffer.from(data)]);
}
function pitchMid() {   // 480 ticks = 0.5 s (120 bpm)
    let o = 0; const e = (t, b) => [t, b, o++];
    return midi([e(0, [0xc0, 0]), e(0, [0x90, 81, 100]), e(960, [0x80, 81, 0]),
        e(960, [0xc1, 1]), e(960, [0x91, 60, 100]), e(1200, [0x81, 60, 0]),
        e(1200, [0x99, 36, 100]), e(1440, [0x89, 36, 0]), e(1920, [0xb0, 7, 100])], 480);
}
function denseMid() {
    let o = 0; const ev = [];
    const e = (t, b) => ev.push([t, b, o++]);
    for (let ch = 0; ch < 16; ch++) e(0, [0xc0 | ch, (ch * 8) & 127]);
    for (let beat = 0; beat < 40; beat++)
        for (let ch = 0; ch < 16; ch++)
            for (let n = 0; n < 6; n++) {
                const key = 36 + ((beat * 7 + ch * 5 + n * 4) % 60);
                e(beat * 240, [0x90 | ch, key, 60 + n * 10]); e(beat * 240 + 230, [0x80 | ch, key, 0]);
            }
    return midi(ev, 480);
}

function analyze(file, from, to) {
    const b = fs.readFileSync(file);
    if (b.toString('latin1', 0, 4) !== 'RIFF' || b.toString('latin1', 8, 12) !== 'WAVE') throw new Error('not a WAV file');
    let p = 12, rate = 0, ch = 0, data = null;
    while (p + 8 <= b.length) {
        const id = b.toString('latin1', p, p + 4), n = b.readUInt32LE(p + 4);
        if (id === 'fmt ') { ch = b.readUInt16LE(p + 10); rate = b.readUInt32LE(p + 12); }
        if (id === 'data') data = b.subarray(p + 8, p + 8 + n);
        p += 8 + n + (n & 1);
    }
    const frames = data.length / 2 / ch;
    let peak = 0, nonzero = 0;
    for (let i = 0; i < data.length / 2; i++) { const v = data.readInt16LE(2 * i); peak = Math.max(peak, Math.abs(v)); if (v) nonzero++; }
    const a = Math.floor(from * rate), z = Math.min(frames, Math.floor(to * rate));
    let first = -1, lastc = -1, count = 0;
    for (let i = a + 1; i < z; i++) {
        const x0 = data.readInt16LE(2 * ch * (i - 1)), x1 = data.readInt16LE(2 * ch * i);
        if (x0 < 0 && x1 >= 0) { const t = i - 1 + (-x0) / (x1 - x0); if (first < 0) first = t; else count++; lastc = t; }
    }
    const hz = count > 0 ? count * rate / (lastc - first) : 0;
    console.log(`wav: ${frames} frames (${(frames / rate).toFixed(3)} s at ${rate}), peak ${peak}, non-zero samples ${nonzero}, ` +
        `pitch ${from}-${to} s: ${hz.toFixed(2)} Hz (${count} periods)`);
}

const [cmd, a1, a2, a3] = process.argv.slice(2);
if (cmd === 'write' && a1) {
    fs.mkdirSync(a1, { recursive: true });
    const files = { 'test.sf2': smallSf2(), 'full.sf2': fullSf2(), 'pitch.mid': pitchMid(), 'dense.mid': denseMid() };
    for (const [n, buf] of Object.entries(files)) { fs.writeFileSync(path.join(a1, n), buf); console.log(`${n}: ${buf.length} bytes`); }
} else if (cmd === 'analyze' && a1) {
    analyze(a1, Number(a2 || 0), Number(a3 || 1));
} else {
    console.error('usage: node make-test-sf2.js write <folder> | analyze <file.wav> <from_s> <to_s>');
    process.exit(2);
}

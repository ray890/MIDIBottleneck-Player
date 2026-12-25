// writes a silent SF2 of our own with many instruments, for the partial-load tests (never the user's soundfonts). Node only.
//   node make-multi-sf2.js <out.sf2> <variation banks> <frames per sample> [share]
// Presets: bank 0 programs 0-127 (one sample each), the standard drum kit (bank 128 program 0, 4 samples), and for each variation bank
// 1..N programs 0-127 with one sample each; with "share" the variation presets use bank 0's instruments (no extra samples).
'use strict';
const fs = require('fs');
function chunk(id, body) { const h = Buffer.alloc(8); h.write(id, 0, 'latin1'); h.writeUInt32LE(body.length, 4); return Buffer.concat([h, body, body.length & 1 ? Buffer.alloc(1) : Buffer.alloc(0)]); }
function list(type, parts) { return chunk('LIST', Buffer.concat([Buffer.from(type, 'latin1'), ...parts])); }
function name20(s) { const b = Buffer.alloc(20); b.write(s.slice(0, 19), 0, 'latin1'); return b; }
function u16(v) { const b = Buffer.alloc(2); b.writeUInt16LE(v); return b; }
function u32(v) { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0); return b; }
const gen = (op, amount) => Buffer.concat([u16(op), u16(amount)]);
const genRange = (op, lo, hi) => Buffer.from([op & 255, op >> 8, lo, hi]);
const [out, vText, fText, share] = process.argv.slice(2);
const V = Number(vText), F = Number(fText);
if (!out || !(V >= 0) || !(F >= 4)) { console.error('usage: node make-multi-sf2.js <out.sf2> <variation banks> <frames per sample> [share]'); process.exit(2); }
// instruments: 0-127 melodic, 128 drum kit (4 zones), then (unless share) 129.. variation
const nInst = 129 + (share === 'share' ? 0 : 128 * V);
const nSamples = 128 + 4 + (share === 'share' ? 0 : 128 * V);
const GUARD = 46, starts = []; for (let i = 0; i < nSamples; i++) starts.push(i * (F + GUARD));
const smplBytes = nSamples * (F + GUARD) * 2;
const shdr = Buffer.concat([...starts.map((s, i) => Buffer.concat([name20('s' + i), u32(s), u32(s + F), u32(s), u32(s + 1), u32(22050), Buffer.from([60, 0]), u16(0), u16(1)])),
  Buffer.concat([name20('EOS'), u32(0), u32(0), u32(0), u32(0), u32(0), Buffer.from([0, 0]), u16(0), u16(0)])]);
const igen = [], ibag = [], inst = [];
function addInst(nm, samples) {
  inst.push(Buffer.concat([name20(nm), u16(ibag.length)]));
  samples.forEach((smp, k) => { ibag.push(Buffer.concat([u16(igen.length), u16(0)])); if (samples.length > 1) igen.push(genRange(43, 36 + k, 36 + k)); igen.push(gen(53, smp)); });
}
for (let i = 0; i < 128; i++) addInst('Inst' + i, [i]);
addInst('Drums', [128, 129, 130, 131]);
if (share !== 'share') for (let b = 1; b <= V; b++) for (let p = 0; p < 128; p++) addInst('V' + b + 'P' + p, [132 + (b - 1) * 128 + p]);
inst.push(Buffer.concat([name20('EOI'), u16(ibag.length)])); ibag.push(Buffer.concat([u16(igen.length), u16(0)])); igen.push(gen(0, 0));
const phdr = [], pbag = [], pgen = [];
function addPreset(nm, prog, bank, instIdx) { phdr.push(Buffer.concat([name20(nm), u16(prog), u16(bank), u16(pbag.length), u32(0), u32(0), u32(0)])); pbag.push(Buffer.concat([u16(pgen.length), u16(0)])); pgen.push(gen(41, instIdx)); }
for (let p = 0; p < 128; p++) addPreset('Piano' + p, p, 0, p);
addPreset('Standard Kit', 0, 128, 128);
for (let b = 1; b <= V; b++) for (let p = 0; p < 128; p++) addPreset('Var' + b + ' ' + p, p, b, share === 'share' ? p : 129 + (b - 1) * 128 + p);
phdr.push(Buffer.concat([name20('EOP'), u16(0), u16(0), u16(pbag.length), u32(0), u32(0), u32(0)])); pbag.push(Buffer.concat([u16(pgen.length), u16(0)])); pgen.push(gen(0, 0));
const pdta = list('pdta', [chunk('phdr', Buffer.concat(phdr)), chunk('pbag', Buffer.concat(pbag)), chunk('pmod', Buffer.alloc(10)), chunk('pgen', Buffer.concat(pgen)),
  chunk('inst', Buffer.concat(inst)), chunk('ibag', Buffer.concat(ibag)), chunk('imod', Buffer.alloc(10)), chunk('igen', Buffer.concat(igen)), chunk('shdr', shdr)]);
const sdta = list('sdta', [chunk('smpl', Buffer.alloc(smplBytes))]);
const info = list('INFO', [chunk('ifil', Buffer.concat([u16(2), u16(1)])), chunk('INAM', Buffer.from('MIDIBN multi test\0', 'latin1'))]);
const body = Buffer.concat([Buffer.from('sfbk', 'latin1'), info, sdta, pdta]);
const h = Buffer.alloc(8); h.write('RIFF', 0, 'latin1'); h.writeUInt32LE(body.length, 4);
fs.writeFileSync(out, Buffer.concat([h, body]));
console.log(`${out}: ${fs.statSync(out).size} bytes, ${phdr.length - 1} presets, ${nSamples} samples of ${F} frames`);

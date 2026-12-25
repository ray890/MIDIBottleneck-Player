// writes a big, valid SF2 of our own for memory tests (never the user's soundfonts). Node only.
//   node make-big-sf2.js <out.sf2> <MB>      about <MB> megabytes of sample data: pieces of 4,000,000 frames (8 MB each, under
//                                            the 16 MB wave limit), one preset "Big" (program 0) with one zone per piece
//                                            (key = n mod 128, velocity layer = n div 128); the samples are silent.
//   node make-big-sf2.js <out.sf2> <MB> over   the same plus one piece of 9,000,000 frames (18 MB, over the 16 MB limit)
//                                            with its own zone: the converter must leave exactly that zone out.
// Written in pieces, so it never holds the file in memory. Prints the file size and the number of pieces.
'use strict';
const fs = require('fs');

function chunkHead(id, size) { const h = Buffer.alloc(8); h.write(id, 0, 'latin1'); h.writeUInt32LE(size, 4); return h; }
function chunk(id, body) { return Buffer.concat([chunkHead(id, body.length), body, body.length & 1 ? Buffer.alloc(1) : Buffer.alloc(0)]); }
function list(type, parts) { const b = Buffer.concat([Buffer.from(type, 'latin1'), ...parts]); return chunk('LIST', b); }
function name20(s) { const b = Buffer.alloc(20); b.write(s.slice(0, 19), 0, 'latin1'); return b; }
function u16(v) { const b = Buffer.alloc(2); if (v < 0) b.writeInt16LE(v); else b.writeUInt16LE(v); return b; }
function u32(v) { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0); return b; }
const gen = (op, amount) => Buffer.concat([u16(op), u16(amount)]);
const genRange = (op, lo, hi) => Buffer.from([op & 255, op >> 8, lo, hi]);

const [out, mbText, over] = process.argv.slice(2);
const mb = Number(mbText);
if (!out || !(mb > 0)) { console.error('usage: node make-big-sf2.js <out.sf2> <MB> [over]'); process.exit(2); }
const FRAMES = 4000000, GUARD = 46;
const sizes = [];
for (let n = 0; n * (FRAMES + GUARD) * 2 < mb * 1024 * 1024; n++) sizes.push(FRAMES);
if (over === 'over') sizes.push(9000000);
if (sizes.length > 1024) { console.error('too many pieces (at most 1024)'); process.exit(2); }
const starts = []; let at = 0;
for (const s of sizes) { starts.push(at); at += s + GUARD; }
const smplBytes = at * 2;

const shdr = Buffer.concat([...sizes.map((s, i) => Buffer.concat([name20('p' + i), u32(starts[i]), u32(starts[i] + s), u32(starts[i]), u32(starts[i] + 1),
    u32(22050), Buffer.from([60, 0]), u16(0), u16(1)])),
    Buffer.concat([name20('EOS'), u32(0), u32(0), u32(0), u32(0), u32(0), Buffer.from([0, 0]), u16(0), u16(0)])]);
const igen = [], ibag = [];
sizes.forEach((s, i) => {
    ibag.push(Buffer.concat([u16(igen.length), u16(0)]));
    igen.push(genRange(43, i % 128, i % 128), genRange(44, Math.floor(i / 128) * 16, Math.floor(i / 128) * 16 + 15), gen(53, i));
});
ibag.push(Buffer.concat([u16(igen.length), u16(0)])); igen.push(gen(0, 0));
const imod = [Buffer.alloc(10)];
const inst = [Buffer.concat([name20('Big'), u16(0)]), Buffer.concat([name20('EOI'), u16(sizes.length)])];
const phdr = [Buffer.concat([name20('Big'), u16(0), u16(0), u16(0), u32(0), u32(0), u32(0)]), Buffer.concat([name20('EOP'), u16(0), u16(0), u16(1), u32(0), u32(0), u32(0)])];
const pbag = [Buffer.concat([u16(0), u16(0)]), Buffer.concat([u16(1), u16(0)])];
const pgen = [gen(41, 0), gen(0, 0)];
const pmod = [Buffer.alloc(10)];
const pdta = list('pdta', [chunk('phdr', Buffer.concat(phdr)), chunk('pbag', Buffer.concat(pbag)), chunk('pmod', Buffer.concat(pmod)),
    chunk('pgen', Buffer.concat(pgen)), chunk('inst', Buffer.concat(inst)), chunk('ibag', Buffer.concat(ibag)),
    chunk('imod', Buffer.concat(imod)), chunk('igen', Buffer.concat(igen)), chunk('shdr', shdr)]);
const info = list('INFO', [chunk('ifil', Buffer.concat([u16(2), u16(1)])), chunk('INAM', Buffer.from('MIDIBN big test\0', 'latin1'))]);
const sdtaHead = Buffer.concat([chunkHead('LIST', 4 + 8 + smplBytes), Buffer.from('sdta', 'latin1'), chunkHead('smpl', smplBytes)]);
const riffSize = 4 + info.length + sdtaHead.length + smplBytes + pdta.length;
if (riffSize >= 0xFFFFFFF0) { console.error('file would be 4 GB or more'); process.exit(2); }
const fd = fs.openSync(out, 'w');
fs.writeSync(fd, Buffer.concat([chunkHead('RIFF', riffSize), Buffer.from('sfbk', 'latin1'), info, sdtaHead]));
const zero = Buffer.alloc(1 << 20);
for (let left = smplBytes; left > 0; left -= zero.length) fs.writeSync(fd, zero, 0, Math.min(left, zero.length));
fs.writeSync(fd, pdta);
fs.closeSync(fd);
console.log(`${out}: ${fs.statSync(out).size} bytes, ${sizes.length} pieces${over === 'over' ? ' (the last is 18 MB, over the 16 MB limit)' : ''}`);

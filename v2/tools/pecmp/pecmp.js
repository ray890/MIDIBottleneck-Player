// pecmp: compare PE files byte for byte after zeroing the fields a linker writes fresh each build:
// COFF TimeDateStamp, optional-header CheckSum, export / resource directory timestamps, debug directory timestamps
// and the CodeView (RSDS) GUID. Everything else must match.
// usage: node pecmp.js <dirA> <dirB>   (every .exe/.dll of A against the same name in B)
//        node pecmp.js <fileA> <fileB>
// exit 0 = all identical, 1 = some differ, 2 = ERROR (input missing/unreadable; no verdict).
'use strict';
const fs = require('fs'), path = require('path');
function fail(m) { console.log('PECMP ERROR: ' + m); process.exit(2); }
function rvaToOff(b, secs, rva) { for (const s of secs) if (rva >= s.va && rva < s.va + Math.max(s.vs, s.rawsz)) return s.raw + (rva - s.va); return -1; }
function normalise(buf, name) {
  const b = Buffer.from(buf);
  if (b.length < 0x100 || b.readUInt16LE(0) !== 0x5a4d) fail(name + ' is not a PE file');
  const pe = b.readUInt32LE(0x3c);
  if (b.toString('latin1', pe, pe + 4) !== 'PE\0\0') fail(name + ' has no PE signature');
  b.writeUInt32LE(0, pe + 8);                      // COFF TimeDateStamp
  const nsec = b.readUInt16LE(pe + 6), optsz = b.readUInt16LE(pe + 20), opt = pe + 24;
  if (b.readUInt16LE(opt) !== 0x10b) fail(name + ' is not PE32');
  b.writeUInt32LE(0, opt + 64);                    // CheckSum
  const secs = [];
  for (let i = 0; i < nsec; i++) { const o = opt + optsz + i * 40; secs.push({ name: b.toString('latin1', o, o + 8).replace(/\0+$/, ''), vs: b.readUInt32LE(o + 8), va: b.readUInt32LE(o + 12), rawsz: b.readUInt32LE(o + 16), raw: b.readUInt32LE(o + 20) }); }
  const dd = opt + 96;
  for (const idx of [0, 2]) {                      // export, resource directory: TimeDateStamp at +4
    const rva = b.readUInt32LE(dd + idx * 8); if (!rva) continue;
    const o = rvaToOff(b, secs, rva); if (o >= 0) b.writeUInt32LE(0, o + 4);
  }
  const drva = b.readUInt32LE(dd + 6 * 8), dsz = b.readUInt32LE(dd + 6 * 8 + 4);   // debug directory (RVA)
  if (drva) {
    const o = rvaToOff(b, secs, drva);
    for (let i = 0; o >= 0 && i < dsz / 28; i++) {
      const e = o + i * 28; b.writeUInt32LE(0, e + 4);
      const type = b.readUInt32LE(e + 12), ptr = b.readUInt32LE(e + 24);
      if (type === 2 && ptr && b.toString('latin1', ptr, ptr + 4) === 'RSDS') b.fill(0, ptr + 4, ptr + 20);
    }
  }
  return { b, secs };
}
function secOf(secs, off) { for (const s of secs) if (off >= s.raw && off < s.raw + s.rawsz) return s.name; return 'header/other'; }
function cmp(fa, fb) {
  let a, b;
  try { a = normalise(fs.readFileSync(fa), fa); b = normalise(fs.readFileSync(fb), fb); } catch (e) { if (e.code) fail(e.message); throw e; }
  if (a.b.length !== b.b.length) return { diff: Math.abs(a.b.length - b.b.length) + 1, note: 'sizes differ ' + a.b.length + ' vs ' + b.b.length };
  let n = 0; const by = {};
  for (let i = 0; i < a.b.length; i++) if (a.b[i] !== b.b[i]) { n++; const s = secOf(a.secs, i); by[s] = (by[s] || 0) + 1; }
  return { diff: n, note: Object.entries(by).map(([k, v]) => k + ':' + v).join(' ') };
}
const [A, B] = process.argv.slice(2);
if (!A || !B) fail('usage: node pecmp.js <A> <B>');
let sa, sb; try { sa = fs.statSync(A); sb = fs.statSync(B); } catch (e) { fail(e.message); }
let pairs = [];
if (sa.isDirectory() && sb.isDirectory()) {
  const na = fs.readdirSync(A).filter(f => /\.(exe|dll)$/i.test(f)), nb = new Set(fs.readdirSync(B).filter(f => /\.(exe|dll)$/i.test(f)));
  for (const f of na) { if (!nb.has(f)) { console.log('ONLY-IN-A ' + f); process.exitCode = 1; continue; } pairs.push([f, path.join(A, f), path.join(B, f)]); nb.delete(f); }
  for (const f of nb) { console.log('ONLY-IN-B ' + f); process.exitCode = 1; }
} else if (sa.isFile() && sb.isFile()) pairs.push([path.basename(A), A, B]); else fail('both arguments must be folders or both files');
if (!pairs.length) fail('no .exe/.dll files to compare');
let same = 0, differ = 0;
for (const [n, fa, fb] of pairs) { const r = cmp(fa, fb); if (r.diff === 0) same++; else { differ++; console.log('DIFF ' + n + ' ' + r.diff + ' bytes (' + r.note + ')'); } }
console.log('PECMP: ' + pairs.length + ' compared, ' + same + ' identical, ' + differ + ' differ');
process.exit(differ || process.exitCode ? 1 : 0);

// an independent reader of format 2 MIDI files (several separate songs in one file), to check the player's.
//   node f2read.js list <midi folder> <list.txt>       writes the paths of the format 2 files (only headers are read)
//   node f2read.js compare <list.txt> <ours.tsv>       ours: the output of midibn-format2-tests --list <list.txt>
// Compares, song by song, the number of songs that hold notes, their notes, lengths and names. The files are only read.
// Exit 0: all agree; 1: a difference; 2: ERROR (could not run).
'use strict';
const fs = require('fs'), path = require('path');
const stop = (m) => { console.log('ERROR ' + m); process.exit(2); };

// Every track as a song of its own: { notes, us, name }. Throws on anything out of order.
function songs(b) {
  let p = 0;
  if (b.toString('latin1', 0, 4) === 'RIFF') { p = b.indexOf('data', 12, 'latin1') + 8; }
  if (b.toString('latin1', p, p + 4) !== 'MThd') throw Error('no header');
  const format = b.readUInt16BE(p + 8), count = b.readUInt16BE(p + 10), division = b.readUInt16BE(p + 12);
  if (format !== 2) throw Error('format ' + format);
  p += 8 + b.readUInt32BE(p + 4);
  const out = [];
  while (out.length < count) {
    if (p + 8 > b.length) throw Error(`track ${out.length + 1} of ${count} is not there`);
    const id = b.toString('latin1', p, p + 4), end = p + 8 + b.readUInt32BE(p + 4);
    let q = p + 8;
    p = end;
    if (id !== 'MTrk') continue;
    if (end > b.length) throw Error('track cut short');
    const vlq = () => { let v = 0, c; do { c = b[q++]; v = v * 128 + (c & 127); } while (c & 128); return v; };
    let running = 0, notes = 0, name = '', tempo = 500000, units = 0;   // units: microseconds x division
    while (q < end) {
      units += vlq() * tempo;
      let s = b[q];
      if (s & 0x80) q++; else s = running;
      if (s === 0xFF) {
        const type = b[q++], n = vlq();
        if (type === 0x51 && n === 3) tempo = b.readUIntBE(q, 3);
        if (type === 3 && !name) name = b.toString('latin1', q, q + n);
        q += n;
      } else if (s === 0xF0 || s === 0xF7) { const n = vlq(); q += n; }
      else {
        if (s < 0x80 || s >= 0xF0) throw Error('unexpected byte');
        running = s;
        if (s >> 4 === 9 && b[q + 1] > 0) notes++;
        q += s >> 4 === 12 || s >> 4 === 13 ? 1 : 2;
      }
    }
    if (q !== end) throw Error('track does not end at its end');
    out.push({ notes, us: units / division, name });
  }
  return out;
}

const [mode, first, second] = process.argv.slice(2);
if (!second || !fs.existsSync(first)) stop('usage: node f2read.js list <midi folder> <list.txt> | compare <list.txt> <ours.tsv>');
if (mode === 'list') {
  const found = [], h = Buffer.alloc(4096);
  (function walk(d) {
    for (const e of fs.readdirSync(d, { withFileTypes: true })) {
      const f = path.join(d, e.name);
      if (e.isDirectory()) { walk(f); continue; }
      if (!/\.(mid|midi|rmi|kar)$/i.test(e.name)) continue;
      const fd = fs.openSync(f, 'r'), n = fs.readSync(fd, h, 0, h.length, 0);
      fs.closeSync(fd);
      const at = h.subarray(0, n).toString('latin1', 0, 4) === 'RIFF' ? h.subarray(0, n).indexOf('MThd') : 0;
      if (at >= 0 && n >= at + 14 && h.toString('latin1', at, at + 4) === 'MThd' && h.readUInt16BE(at + 8) === 2) found.push(f);
    }
  })(first);
  fs.writeFileSync(second, found.join('\n') + '\n');
  console.log(`${found.length} format 2 files`);
} else if (mode === 'compare') {
  if (!fs.existsSync(second)) stop('no ' + second);
  const ours = new Map();
  for (const l of fs.readFileSync(second, 'utf8').split(/\r?\n/)) {
    const c = l.split('\t');
    if (c[0] !== 'S' && c[0] !== 'E') continue;
    if (!ours.has(c[1])) ours.set(c[1], []);
    ours.get(c[1]).push(c);
  }
  let files = 0, same = 0, compared = 0, several = 0, repaired = 0, silentTracks = 0, unnamed = 0;
  for (const f of fs.readFileSync(first, 'utf8').split(/\r?\n/).filter(Boolean)) {
    files++;
    const bad = (m) => console.log(`DIFFERENT ${f}: ${m}`);
    let all;
    try { all = songs(fs.readFileSync(f)); } catch (e) { bad('independent reader: ' + e.message); continue; }
    const theirs = all.filter((s) => s.notes > 0), mine = ours.get(f) || [];
    silentTracks += all.length - theirs.length;
    if (theirs.length > 1) several++;
    if (mine.length !== Math.max(1, theirs.length) || mine.some((c) => c[0] === 'E')) { bad(`songs ${theirs.length}, ours ${mine.length} ${mine[0] ? mine[0][2] : ''}`); continue; }
    let ok = true;
    theirs.forEach((s, i) => {
      const [, , , , notes, us, rep, name] = mine[i];
      const plain = (t) => t.replace(/[^\x20-\x7e]/g, '?').replace(/\s+/g, ' ').trim();
      if (+rep) repaired++;
      if (!plain(s.name)) unnamed++;
      if (+notes !== s.notes || Math.abs(+us - s.us) > 1 || (plain(s.name) !== plain(name || ''))) { ok = false; bad(`song ${i + 1}: ${s.notes} ${s.us.toFixed(1)} "${plain(s.name)}", ours ${notes} ${us} "${name}"`); }
      compared++;
    });
    if (ok) same++;
  }
  console.log(`files ${files}, agreeing ${same}, songs compared ${compared}, files with several songs ${several}, tracks without notes ${silentTracks}, songs without a name ${unnamed}, repaired ${repaired}`);
  process.exit(files > 0 && same === files ? 0 : 1);
} else stop('unknown mode ' + mode);

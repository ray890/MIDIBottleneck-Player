// finds holes in the sound of midibn-hole-replay's table: a stretch of 10 ms or more, inside a run, at least 12 dB below the
// level just before it (the middle level of the 150 ms before); a real gap of the output counts as silence.
// usage: node hole_find.js OUT.csv [REFERENCE.csv] [lines]    with a reference, a dip the song itself has at that place is left out
//        node hole_find.js --self                  a made-up steady sound with a 40 ms hole (must be found) and without one (must not)
// Exit code 0 = measured (or the self test passed), 1 = the self test failed, 2 = could not run (RESULT: ERROR).
'use strict';
const fs = require('fs');
const median = a => { const b = [...a].sort((x, y) => x - y); return b.length ? b[b.length >> 1] : -120; };
function table(path) {
  const lines = fs.readFileSync(path, 'utf8').trim().split(/\r?\n/), names = lines[0].split(',');
  if (names[0] !== 'ms' || lines.length < 20) throw new Error('not a table of midibn-hole-replay: ' + path);
  return lines.slice(1).map(l => { const v = l.split(','), o = {}; names.forEach((n, i) => { o[n] = +v[i]; }); return o; });
}
// the level every 1 ms: {ms, db, row}
function levels(rows) {
  const out = [];
  let t = Math.ceil(rows[0].ms);
  rows.forEach((r, i) => {
    if (r.gap_ms > 0) for (; t < r.ms; t++) out.push({ ms: t, db: -120, row: i, gap: true });
    const end = i + 1 < rows.length ? rows[i + 1].ms - rows[i + 1].gap_ms : r.ms + 3, half = (r.ms + end) / 2;
    for (; t < end; t++) out.push({ ms: t, db: t < half ? r.db_a : r.db_b, row: i });
  });
  return out;
}
function songLevel(ref) {
  const by = new Map();
  for (const r of ref) { const k = Math.round(r.song_s * 200); by.set(k, Math.max(r.db_a, r.db_b, by.has(k) ? by.get(k) : -120)); }
  return s => { let m = -120; for (let k = -2; k <= 2; k++) { const v = by.get(Math.round(s * 200) + k); if (v !== undefined && v > m) m = v; } return m; };
}
function holes(rows, ref) {
  const lv = levels(rows), found = [], refAt = ref ? songLevel(ref) : null;
  for (let i = 160; i < lv.length; i++) {
    const row = rows[lv[i].row];
    if (rows[lv[i - 160].row].run !== row.run) continue;
    const before = median(lv.slice(i - 150, i).map(x => x.db));
    if (before < -60 || lv[i].db > before - 12) continue;
    let e = i, lowest = 0;
    for (; e < lv.length && lv[e].db <= before - 12; e++) lowest = Math.min(lowest, lv[e].db);
    if (e - i >= 10 && e < lv.length - 60) {
      const dip = refAt ? median(Array.from({ length: 30 }, (_, k) => refAt(row.song_s - 0.15 + k * 0.005))) - refAt(row.song_s + (e - i) / 2000) : 0;
      if (dip < 8) found.push({ long: e - i, before, lowest, gap: lv.slice(i, e).filter(x => x.gap).length, first: lv[i].row, last: lv[e].row, song: row.song_s, run: row.run });
    }
    i = e;
  }
  return found;
}
function self() {
  const make = hole => Array.from({ length: 700 }, (_, k) => { const t = k * 2.9, d = hole && t > 1000 && t < 1040 ? -60 : -20 + 3 * Math.sin(k); return { ms: t, run: 0, song_s: 122 + t / 1000, gap_ms: 0, db_a: d, db_b: d }; });
  const gapped = make(false).map((r, k) => (k < 350 ? r : Object.assign(r, { ms: r.ms + 25, gap_ms: k === 350 ? 25 : 0 })));
  const a = holes(make(true)), b = holes(make(false)), c = holes(gapped);
  const ok = a.length === 1 && a[0].long >= 36 && a[0].long <= 44 && b.length === 0 && c.length === 1 && c[0].gap >= 24 && c[0].gap <= 26;
  console.log(`with a 40 ms hole: ${a.map(h => h.long + ' ms').join(', ') || 'none'}; without: ${b.length} found; with a 25 ms stop of the output: ${c.map(h => h.gap + ' ms').join(', ') || 'none'}\nRESULT: ${ok ? 'PASS' : 'FAIL'}`);
  return ok ? 0 : 1;
}
try {
  const a = process.argv.slice(2);
  if (a[0] === '--self') process.exitCode = self();
  else {
    if (!a[0]) throw new Error('usage: hole_find.js OUT.csv [REFERENCE.csv] [lines]');
    const show = a.includes('lines'), files = a.filter(x => x !== 'lines'), rows = table(files[0]);
    const f = holes(rows, files[1] ? table(files[1]) : null);
    for (const h of f) {
      console.log(`run ${h.run + 1}, song ${h.song.toFixed(3)} s: ${h.long} ms, from ${h.before.toFixed(0)} dB to ${h.lowest.toFixed(0)} dB; of it ${h.gap} ms no output at all`);
      if (show) for (let i = Math.max(0, h.first - 6); i <= Math.min(rows.length - 1, h.last + 2); i++) {
        const r = rows[i];
        console.log(`  ${i >= h.first && i < h.last ? '*' : ' '}${r.ms.toFixed(0)}: ${r.db_a.toFixed(0)}/${r.db_b.toFixed(0)} dB lim ${r.limiter_db}; held ${r.held} rel ${r.release} end ${r.muting} wait ${r.waiting} limit ${r.limit}; new ${r.started} stolen ${r.stolen} refused ${r.refused} shed ${r.shed}; pend ${r.pending} drop ${r.dropped} late ${r.late_ms}; busy ${r.busy_ms} res ${r.reserve_ms} gap ${r.gap_ms}${r.behind ? ' B' : ''}`);
      }
    }
    console.log(`${f.length} holes, ${f.reduce((x, h) => x + h.long, 0)} ms in all\nRESULT: MEASURED`);
  }
} catch (e) { console.log('RESULT: ERROR ' + e.message); process.exitCode = 2; }

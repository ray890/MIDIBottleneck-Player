// compare-readers.js: loads the same songs with two builds of midibn-load-scan and compares what they read.
//   node compare-readers.js run <old.exe> <new.exe> <folder> <work folder> [max MB (2)] [processes (6)] [minutes (9)] [part, as 1/3 (1/1)]
//   node compare-readers.js cmp <work folder>
// The songs are only read, in place. Each process loads one share of the list with the old build, then with the new one (every second
// share the other way round, so neither build always finds the files already cached). Below Normal priority. Exit codes: 0 finished, 2 ERROR.
'use strict'; const fs = require('fs'), path = require('path'), os = require('os'), { spawn } = require('child_process');
const [mode, ...a] = process.argv.slice(2);
const fail = m => { console.log('ERROR: ' + m); process.exit(2); };
if (mode === 'run') run().catch(e => fail(e.message)); else if (mode === 'cmp') cmp(a[0]); else fail('usage: compare-readers.js run|cmp ...');

async function run() {
  const [oldExe, newExe, folder, work] = a, max = (+a[4] || 2) * 1048576, procs = Math.min(+a[5] || 6, Math.floor(os.cpus().length / 2)), minutes = +a[6] || 9;
  const [part, partsOf] = (a[7] || '1/1').split('/').map(Number); if (!(part >= 1 && part <= partsOf)) fail('part must look like 1/3');
  for (const f of [oldExe, newExe, folder]) if (!f || !fs.existsSync(f)) fail('not found: ' + f);
  if (!work) fail('no work folder'); fs.mkdirSync(work, { recursive: true });
  if (fs.readdirSync(work).length) fail('the work folder is not empty: ' + work);
  const files = []; let bigger = 0;
  (function walk(d) { for (const e of fs.readdirSync(d, { withFileTypes: true })) { const f = path.join(d, e.name); if (e.isDirectory()) walk(f);
    else if (/\.(mid|midi|kar|rmi)$/i.test(e.name)) { const n = fs.statSync(f).size; if (n > max) bigger++; else files.push([n, f]); } } })(folder);
  const all = files.length; for (let k = all - 1; k >= 0; k--) if (k % partsOf !== part - 1) files.splice(k, 1);
  if (!files.length) fail('no songs in ' + folder);
  console.log(`part ${part} of ${partsOf}: ${files.length} of ${all} songs`);
  const deadline = Date.now() + minutes * 60000; const children = new Set(); let late = false;
  const one = (exe, list, out) => new Promise((ok, no) => { const c = spawn(exe, [list, out], { stdio: 'ignore', windowsHide: true }); children.add(c);
    try { os.setPriority(c.pid, os.constants.priority.PRIORITY_BELOW_NORMAL); } catch (e) { console.log('priority not set: ' + e.message); }
    c.on('error', no); c.on('exit', code => { children.delete(c); code === 0 ? ok() : no(new Error((late ? 'time limit, ' : '') + path.basename(out) + ' ended with ' + code)); }); });
  const timer = setTimeout(() => { late = true; for (const c of children) c.kill(); }, deadline - Date.now());
  const t0 = Date.now();
  await Promise.all(Array.from({ length: procs }, async (_, i) => {
    const list = path.join(work, `list${i}.txt`); fs.writeFileSync(list, files.filter((_, k) => k % procs === i).map(f => f.join('\t')).join('\n') + '\n');
    const jobs = [[oldExe, `old${i}.tsv`], [newExe, `new${i}.tsv`]]; if (i & 1) jobs.reverse();
    for (const [exe, out] of jobs) await one(exe, list, path.join(work, out)); }));
  clearTimeout(timer); console.log(`songs ${files.length}, larger than the limit and left out ${bigger}, ${procs} processes, ${((Date.now() - t0) / 1000).toFixed(0)} s`); cmp(work);
}

function cmp(work) {
  if (!work || !fs.existsSync(work)) fail('no work folder');
  const read = kind => { const m = new Map(); for (const f of fs.readdirSync(work)) if (f.startsWith(kind) && f.endsWith('.tsv'))
    for (const l of fs.readFileSync(path.join(work, f), 'utf8').split('\n')) { const c = l.split('\t'); if (c.length === 13) m.set(c[0], c); else if (l) fail('odd line in ' + f + ': ' + l.slice(0, 80)); } return m; };
  const o = read('old'), n = read('new'); let listed = 0;
  for (const f of fs.readdirSync(work)) if (/^list\d+\.txt$/.test(f)) listed += fs.readFileSync(path.join(work, f), 'utf8').split('\n').filter(Boolean).length;
  if (!o.size || o.size !== listed || n.size !== listed) fail(`not finished: listed ${listed}, old ${o.size}, new ${n.size}`);
  let same = 0, refusedBoth = 0, repairedBoth = 0, msOld = 0, msNew = 0; const diff = [], slower = [];
  // compared: result, error, events, notes, repairs text, tracks, length in microseconds, checksum of every event
  const parts = [[2, 'result'], [3, 'error'], [4, 'events'], [6, 'notes'], [8, 'repairs'], [9, 'tracks'], [10, 'length'], [11, 'checksum']];
  for (const [f, x] of o) { const y = n.get(f); if (!y) fail('missing in new: ' + f); const d = parts.filter(([k]) => x[k] !== y[k]);
    if (d.length) { diff.push([f, x, y]); continue; } same++; if (x[2] !== 'OK') { refusedBoth++; continue; } if (x[8]) { repairedBoth++; continue; }
    msOld += +x[12]; msNew += +y[12]; slower.push(+y[12] - +x[12]); }
  const s = c => c[2] === 'OK' ? `${c[6]} notes, ${c[4]} events, ${c[9]} tracks, ${(c[10] / 1e6).toFixed(1)} s${c[8] ? ' [' + c[8] + ']' : ''}` : c[2] + ' ' + c[3].split('raw: ').pop();
  for (const [f, x, y] of diff) console.log(`DIFF ${f}\n  old: ${s(x)}\n  new: ${s(y)}`);
  slower.sort((p, q) => p - q);
  console.log(`compared ${o.size}: the same ${same} (of them refused by both ${refusedBoth}, repaired alike ${repairedBoth}), different ${diff.length}`);
  console.log(`sound songs ${slower.length}: load time old ${(msOld / 1000).toFixed(2)} s, new ${(msNew / 1000).toFixed(2)} s (${(100 * (msNew / msOld - 1)).toFixed(2)} %), middle difference ${slower.length ? slower[slower.length >> 1].toFixed(4) : '-'} ms`);
  console.log('RESULT: finished');
}

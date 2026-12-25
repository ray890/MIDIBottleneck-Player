// runs the measurements (or the three known cases) and prints one line per run plus a table of middles.
//   node v2/tools/midiproc/run.js <folder of the 64-bit programs> <folder of the 32-bit programs> <results.jsonl> [known|speed|slow|faults]
// Needs both builds (README.md). Opens no MIDI device. Exit: 0 all as expected, 1 a result is not as expected, 2 ERROR (not run).
'use strict';
const fs = require('fs'), path = require('path'), { spawnSync } = require('child_process'), os = require('os');
const [dir64, dir32, out, what = 'known'] = process.argv.slice(2);
if (!dir64 || !dir32 || !out || !['known', 'speed', 'slow', 'faults'].includes(what)) { console.log('ERROR: see the usage at the top of run.js'); process.exit(2); }
const send = path.join(dir64, 'midiproc-send.exe'), helper32 = path.join(dir32, 'midiproc-helper.exe');
for (const f of [send, path.join(dir64, 'midiproc-helper.exe'), helper32])
  if (!fs.existsSync(f)) { console.log('ERROR: missing ' + f); process.exit(2); }

function cpuBusy(ms) {   // how busy the whole PC is, in percent, over a short time
  const read = () => os.cpus().reduce((a, c) => { const t = c.times; a.idle += t.idle; a.all += t.user + t.nice + t.sys + t.irq + t.idle; return a; }, { idle: 0, all: 0 });
  const a = read(); Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms); const b = read();
  return Math.round(100 * (1 - (b.idle - a.idle) / (b.all - a.all)));
}
let bad = 0;
function run(name, args, expect) {
  const busy = cpuBusy(300);
  const r = spawnSync(send, args.split(' '), { encoding: 'utf8', timeout: 40000, windowsHide: true });
  const timedOut = !!(r.error && r.error.code === 'ETIMEDOUT');
  let data = null;
  try { data = JSON.parse(r.stdout); } catch (e) { data = null; }
  const code = timedOut ? 'did not return' : (r.status >>> 0) > 255 ? '0x' + (r.status >>> 0).toString(16) : r.status;
  const ok = expect(code, data || {});
  if (!ok) bad++;
  const rec = { name, args, busy_percent_before: busy, exit: code, as_expected: ok, data };
  fs.appendFileSync(out, JSON.stringify(rec) + '\n');
  console.log(`${ok ? 'as expected ' : 'NOT EXPECTED'} ${name} exit ${code} pc-busy ${busy}%`);
  return rec;
}
const complete = (c, d) => c === 0 && d.pass === true;
const pass = (c, d) => complete(c, d) && d.restarts === 0;   // a restart without an ordered fault is a false alarm
const started = Date.now();
if (what === 'known') {
  run('must pass', '--path ring --rate 100000 --seconds 1', pass);
  run('must fail (a message is skipped)', '--path ring --rate 100000 --seconds 1 --fault skip --fault-at 500', (c, d) => c === 1 && d.pass === false);
  run('missing helper program', '--path ring --seconds 1 --helper X:\\nothing\\none.exe', (c, d) => c === 2 && !!d.error);
} else if (what === 'speed') {
  const paths = [['direct', '--path direct'], ['helper process', '--path ring'], ['helper process, never sleeps', '--path ring --spin 1'],
    ['helper process, each call waits', '--path each'], ['32-bit helper process', '--path ring --helper ' + helper32]];
  for (let round = 1; round <= 5; round++) {   // rounds in turn, so a busy moment does not hit one path only
    for (const rate of [1000, 100000, 3000000]) for (const [n, a] of paths) run(`${n} @${rate}`, `${a} --rate ${rate} --seconds 2`, pass);
    for (const [n, a] of paths) run(`${n} @max`, `${a} --rate max --timing 0 --seconds 2`, pass);
  }
} else if (what === 'slow') {
  // A driver that needs 1 microsecond per message, and a song that wants 2 million per second: it cannot keep up.
  const slow = '--rate 2000000 --work 1000 --seconds 2';
  for (let round = 1; round <= 5; round++) for (const [n, a] of [['direct', '--path direct'], ['65,536 places', '--path ring'], ['256 places', '--path ring --slots 256'], ['each call waits', '--path each']]) {
    run(`slow driver, wait, ${n}`, `${a} ${slow}`, pass);
    run(`slow driver, drop after 10 ms, ${n}`, `${a} ${slow} --drop-ms 10`, pass);
  }
} else {
  for (let i = 0; i < 3; i++) {
    run('crash, direct', '--path direct --rate 100000 --seconds 3 --fault crash --fault-at 100000', c => c === '0xc0000005');
    run('crash, helper', '--path ring --rate 100000 --seconds 3 --fault crash --fault-at 100000', (c, d) => complete(c, d) && d.restarts === 1 && d.noticed_as === 'ended');
    run('hang, helper', '--path ring --rate 100000 --seconds 5 --fault hang --fault-at 100000', (c, d) => complete(c, d) && d.restarts === 1 && d.noticed_as === 'stopped answering');
  }
  run('hang, direct (stopped by this script after 40 s)', '--path direct --rate 100000 --seconds 3 --fault hang --fault-at 100000', c => c === 'did not return');
}
if (what !== 'known') {
  const lines = fs.readFileSync(out, 'utf8').trim().split('\n').map(l => JSON.parse(l)).filter(r => r.data && !r.data.error);
  const by = new Map();
  for (const r of lines) { if (!by.has(r.name)) by.set(r.name, []); by.get(r.name).push(r.data); }
  const mid = (list, f) => { const v = list.map(f).sort((a, b) => a - b); return v[Math.floor(v.length / 2)]; };
  const least = (list, f) => Math.min(...list.map(f));
  console.log('\nmiddle of the runs, then [best run] | runs | per second | send ns | transit us 50/99 (worst of all runs) | lag ms real 99 %, real worst / seen / counted | waiting | lost dropped | cpu sender helper % | noticed ms restart ms start ms');
  for (const [n, l] of by)
    console.log([n, l.length, mid(l, d => d.per_second), mid(l, d => d.send_ns) + ' [' + least(l, d => d.send_ns) + ']', mid(l, d => d.transit_us[0]) + ' / ' + mid(l, d => d.transit_us[1]) + ' [' + least(l, d => d.transit_us[0]) + ' / ' + least(l, d => d.transit_us[1]) + ' / ' + least(l, d => d.transit_us[2]) + '] (' + Math.max(...l.map(d => d.transit_us[2])) + ')',
      mid(l, d => d.real_lag_ms[1]) + ', ' + mid(l, d => d.real_lag_ms[2]) + ' / ' + mid(l, d => d.seen_lag_ms) + ' / ' + mid(l, d => d.counted_lag_ms), mid(l, d => d.most_waiting),
      mid(l, d => d.lost) + ' ' + mid(l, d => d.dropped), mid(l, d => d.cpu_sender_percent) + ' ' + mid(l, d => d.cpu_helper_percent),
      mid(l, d => d.noticed_after_ms) + ' ' + mid(l, d => d.restart_ms) + ' ' + mid(l, d => d.helper_start_ms)].join(' | '));
}
console.log(`${bad === 0 ? 'ALL AS EXPECTED' : bad + ' NOT AS EXPECTED'}, ${Math.round((Date.now() - started) / 1000)} s`);
process.exit(bad === 0 ? 0 : 1);

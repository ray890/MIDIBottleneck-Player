// measurement runner: one midibn-load-flow run at BelowNormal priority with a time limit, its figures
// printed on one line. LOADED: the load finished (the line gives events, partial, cut-tick, flow-ms, the load's own
// peak memory = peak-private-bytes - start-private-bytes, and the process's peak). FAILED: the tool ran and refused
// the song (its error line given). ERROR: the run could not start or finish (missing input, timeout, crash, no
// output) - never LOADED or FAILED then.
// Usage (from any folder; paths may hold spaces):
//   node run-load.js --exe <midibn-load-flow.exe> --song <song.mid> [--minutes N (default 20)] [--label <text>]
//        [-- <args for load-flow, e.g. --cut-tick T, --partial, --phases>]
'use strict';
const fs = require('fs');
const os = require('os');
const { spawn } = require('child_process');

const argv = process.argv.slice(2);
const dash = argv.indexOf('--');
const own = dash >= 0 ? argv.slice(0, dash) : argv;
const extra = dash >= 0 ? argv.slice(dash + 1) : [];
function opt(name, fallback) { const i = own.indexOf(name); return i >= 0 && i + 1 < own.length ? own[i + 1] : fallback; }
const exe = opt('--exe', ''), song = opt('--song', ''), minutes = Number(opt('--minutes', '20'));
const label = opt('--label', song);
function error(text) { console.log(`ERROR ${label}: ${text}`); process.exit(2); }
if (!exe || !song) error('usage: --exe and --song are needed');
if (!fs.existsSync(exe)) error(`exe not found: ${exe}`);
if (!fs.existsSync(song)) error(`song not found: ${song}`);
if (!(minutes > 0)) error('--minutes must be positive');

const child = spawn(exe, [...extra, song], { windowsHide: true });
try { os.setPriority(child.pid, os.constants.priority.PRIORITY_BELOW_NORMAL); } catch (e) { /* reported below */ }
let prioritySet = false;
try { prioritySet = os.getPriority(child.pid) === os.constants.priority.PRIORITY_BELOW_NORMAL; } catch (e) { }
let out = '', err = '', timedOut = false;
child.stdout.on('data', (d) => { out += d; });
child.stderr.on('data', (d) => { err += d; });
const timer = setTimeout(() => { timedOut = true; child.kill(); }, minutes * 60 * 1000);
child.on('error', (e) => { clearTimeout(timer); error(`could not run (${e.message})`); });
child.on('close', (code, signal) => {
    clearTimeout(timer);
    if (timedOut) error(`timed out after ${minutes} minutes (stopped)`);
    const v = {};
    for (const line of out.split(/\r?\n/)) { const m = /^([a-z-]+)=(.*)$/.exec(line); if (m) v[m[1]] = m[2]; }
    const stages = out.split(/\r?\n/).filter((l) => l.startsWith('stage-ms|')).map((l) => l.split('|')[1]);
    const pri = prioritySet ? 'belownormal' : 'priority-not-confirmed';
    if (code === 1 && v.events === undefined) {
        console.log(`FAILED ${label}: ${(err.trim().split(/\r?\n/).pop() || '(no error line)')} (${pri})`);
        process.exit(1);
    }
    if (code !== 0) error(`exit ${code}${signal ? ' signal ' + signal : ''}: ${err.trim().split(/\r?\n/).pop() || ''}`);
    for (const key of ['events', 'partial', 'cut-tick', 'flow-ms', 'peak-private-bytes', 'start-private-bytes'])
        if (v[key] === undefined) error(`no ${key}= line in the output`);
    const own = Number(v['peak-private-bytes']) - Number(v['start-private-bytes']);
    const mb = (n) => (Number(n) / 1048576).toFixed(1);
    console.log(`LOADED ${label}: events=${v.events} partial=${v.partial} cut-tick=${v['cut-tick']} flow-ms=${v['flow-ms']}` +
        ` load-peak-MB=${mb(own)} process-peak-MB=${mb(v['peak-private-bytes'])} duration-us=${v['duration-us']}` +
        ` full-duration-us=${v['full-duration-us']}` + (v['song-checksum'] ? ` checksum=${v['song-checksum']}` : '') +
        ` split-tracks=${v['split-tracks']}` + (stages.length ? ` stages=${stages.join(',')}` : '') + ` (${pri})`);
});

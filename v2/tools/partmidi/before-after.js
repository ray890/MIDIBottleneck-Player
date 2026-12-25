// before/after check: songs that fit must load exactly as before the partial-load change.
// Each song is loaded with the baseline's midibn-load-flow and with the new one twice (as before, and with --partial as
// the 32-bit players now load); the three results must agree: the same song checksum and event count when they load,
// the same exit code and last error line when they refuse the file, and the new runs must not be partial.
// PASS: all agree. FAIL: a difference (printed). ERROR: an input is missing or a run could not start or finish.
// Usage (from any folder; paths may hold spaces):
//   node before-after.js --before <load-flow.exe> --after <load-flow.exe> [--label <text>] <song or folder> ...
//        [--after-args "<args>"]   (extra load-flow args for the new runs only: the script's known FAIL case,
//                                   e.g. "--cut-tick 80000", which must be reported as differing)
//   A folder contributes its .mid, .midi, .rmi and .kar files (not its subfolders).
'use strict';
const fs = require('fs');
const path = require('path');
const { spawnSync } = require('child_process');

const argv = process.argv.slice(2);
const files = [];
let before = '', after = '', label = 'before-after', afterArgs = [];
for (let i = 0; i < argv.length; ++i) {
    if (argv[i] === '--before') before = argv[++i] || '';
    else if (argv[i] === '--after') after = argv[++i] || '';
    else if (argv[i] === '--label') label = argv[++i] || label;
    else if (argv[i] === '--after-args') afterArgs = (argv[++i] || '').split(' ').filter((s) => s.length > 0);
    else files.push(argv[i]);
}
function error(text) { console.log(`ERROR ${label}: ${text}`); process.exit(2); }
if (!before || !after || files.length === 0) error('usage: --before <exe> --after <exe> <song or folder> ...');
for (const p of [before, after, ...files]) if (!fs.existsSync(p)) error(`not found: ${p}`);
const songs = [];
for (const p of files) {
    if (fs.statSync(p).isDirectory()) {
        for (const f of fs.readdirSync(p).sort())
            if (/\.(mid|midi|rmi|kar)$/i.test(f)) songs.push(path.join(p, f));
    } else songs.push(p);
}
if (songs.length === 0) error('no songs found');

function run(exe, song, extra) {
    const r = spawnSync(exe, ['--checksum', ...extra, song], { encoding: 'utf8', maxBuffer: 64 << 20, timeout: 10 * 60 * 1000 });
    if (r.error) error(`${song}: could not run ${exe} (${r.error.message})`);
    if (r.status === null) error(`${song}: ${exe} ended by signal ${r.signal}`);
    const v = {};
    for (const line of r.stdout.split(/\r?\n/)) { const m = /^([a-z-]+)=(.*)$/.exec(line); if (m) v[m[1]] = m[2]; }
    if (r.status === 0 && (v['song-checksum'] === undefined || v.events === undefined))
        error(`${song}: ${exe} loaded but printed no song-checksum= or events= line`);
    const errLine = (r.stderr || '').trim().split(/\r?\n/).pop() || '';
    return { status: r.status, sum: v['song-checksum'], events: v.events, partial: v.partial, err: r.status === 0 ? '' : errLine };
}
const key = (x) => x.status === 0 ? `loaded checksum=${x.sum} events=${x.events}` : `refused exit=${x.status} "${x.err}"`;

let fails = 0, loaded = 0, refused = 0;
for (const song of songs) {
    const a = run(before, song, []), b = run(after, song, afterArgs), c = run(after, song, ['--partial', ...afterArgs]);
    const problems = [];
    if (key(b) !== key(a)) problems.push(`new: ${key(b)}`);
    if (key(c) !== key(a)) problems.push(`new --partial: ${key(c)}`);
    if (b.partial === '1' || c.partial === '1') problems.push('the new load was partial');
    if (problems.length) { ++fails; console.log(`FAIL ${path.basename(song)}: before ${key(a)}; ${problems.join('; ')}`); }
    else { a.status === 0 ? ++loaded : ++refused; console.log(`same ${path.basename(song)}: ${key(a)}`); }
}
console.log(`${fails ? 'FAIL' : 'PASS'} ${label}: ${songs.length} songs, ${loaded} loaded alike, ${refused} refused alike, ${fails} differ`);
process.exit(fails ? 1 : 0);

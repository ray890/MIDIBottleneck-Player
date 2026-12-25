// checker: loads a song with midibn-load-flow and compares the loaded song with a reference, by script.
// PASS: the song's checksum and event count equal the reference's (and, when asked, the load was partial at the
// expected tick, or not partial). FAIL: they differ. ERROR: a run could not start or finish, or an input is missing
// (never PASS or FAIL then).
// Usage (from any folder; paths may hold spaces):
//   node check-cut.js --exe <midibn-load-flow.exe> --song <song.mid> (--ref <ref.mid> | --expect-checksum <hex>)
//        [--expect-partial <tick|any>] [--expect-whole] [--ref-args "<args>"] [--label <text>] -- <args for the song run>
// The reference is loaded whole (with --ref-args, default none); the song run gets --checksum and the args after "--".
'use strict';
const fs = require('fs');
const { spawnSync } = require('child_process');

const argv = process.argv.slice(2);
const dash = argv.indexOf('--');
const own = dash >= 0 ? argv.slice(0, dash) : argv;
const songArgs = dash >= 0 ? argv.slice(dash + 1) : [];
function opt(name, fallback) { const i = own.indexOf(name); return i >= 0 && i + 1 < own.length ? own[i + 1] : fallback; }
const exe = opt('--exe', ''), song = opt('--song', ''), ref = opt('--ref', ''), expectSum = opt('--expect-checksum', '');
const expectPartial = opt('--expect-partial', ''), expectWhole = own.includes('--expect-whole');
const refArgs = opt('--ref-args', '').split(' ').filter((s) => s.length > 0);
const label = opt('--label', song);

function error(text) { console.log(`ERROR ${label}: ${text}`); process.exit(2); }
if (!exe || !song || (!ref && !expectSum)) error('usage: --exe, --song and --ref or --expect-checksum are needed');
for (const [what, p] of [['exe', exe], ['song', song], ['ref', ref]])
    if (p && !fs.existsSync(p)) error(`${what} not found: ${p}`);

function run(file, extra) {
    const r = spawnSync(exe, ['--checksum', ...extra, file], { encoding: 'utf8', maxBuffer: 64 << 20, timeout: 30 * 60 * 1000 });
    if (r.error) error(`${file}: could not run (${r.error.message})`);
    if (r.status !== 0) error(`${file}: exit ${r.status}: ${(r.stderr || '').trim().split('\n').pop()}`);
    const out = {};
    for (const line of r.stdout.split(/\r?\n/)) { const m = /^([a-z-]+)=(.*)$/.exec(line); if (m) out[m[1]] = m[2]; }
    for (const key of ['song-checksum', 'events', 'partial', 'cut-tick'])
        if (out[key] === undefined) error(`${file}: no ${key}= line in the output`);
    return out;
}

const a = run(song, songArgs);
const b = ref ? run(ref, refArgs) : { 'song-checksum': expectSum.toLowerCase(), events: a.events };
const problems = [];
if (a['song-checksum'] !== b['song-checksum']) problems.push(`checksum ${a['song-checksum']} vs reference ${b['song-checksum']}`);
if (a.events !== b.events) problems.push(`events ${a.events} vs reference ${b.events}`);
if (expectPartial && a.partial !== '1') problems.push('not partial');
if (expectPartial && expectPartial !== 'any' && a['cut-tick'] !== expectPartial)
    problems.push(`cut at ${a['cut-tick']}, expected ${expectPartial}`);
if (expectWhole && a.partial !== '0') problems.push(`partial (cut at ${a['cut-tick']}), expected the whole song`);
const summary = `checksum=${a['song-checksum']} events=${a.events} partial=${a.partial} cut-tick=${a['cut-tick']}` +
    ` duration-us=${a['duration-us']} full-duration-us=${a['full-duration-us']}`;
if (problems.length) { console.log(`FAIL ${label}: ${problems.join('; ')} (${summary})`); process.exit(1); }
console.log(`PASS ${label}: ${summary}`);

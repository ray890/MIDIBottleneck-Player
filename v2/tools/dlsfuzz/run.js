// runs the damage tests.   node v2/tools/dlsfuzz/run.js <work folder> <seed> <cases per test> [dls,dll,start] [asan,ub] [first case]
// Checks first that planted faults are reported, a missing file gives ERROR, healthy files load and the known files are handled; then runs the
// cases in blocks, at most 4 processes at once, below normal priority. A crash or hang ends its block at that case; the block goes on after it.
// Results: <work>/result-<seed>.txt, one damaged file per kind of fault in <work>/found. A run of more than 9 minutes stops with NOT RUN.
'use strict';
const fs = require('fs'), path = require('path'), { spawn, spawnSync } = require('child_process');
const [work, seedText, casesText, testsText, buildsText, firstText] = process.argv.slice(2);
const end = (code, text) => { console.log('RESULT: ' + text); process.exit(code); };
if (!work || !/^\d+$/.test(seedText || '') || !/^[1-9]\d*$/.test(casesText || '') || !/^\d*$/.test(firstText || '')) end(2, 'ERROR usage: node run.js <work folder> <seed> <cases per test> [dls,dll,start] [asan,ub] [first case]');
const v2 = path.join(__dirname, '..', '..'), tests = (testsText || 'dls,dll,start').split(','), builds = (buildsText || 'asan,ub').split(',');
for (const t of tests) if (!['dls', 'dll', 'start'].includes(t)) end(2, 'ERROR unknown test ' + t);
const exe = (t, b) => path.join(work, (t === 'dls' ? '' : 'small') + b + '.exe');
for (const t of tests) for (const b of builds) if (!fs.existsSync(exe(t, b))) end(2, 'ERROR ' + exe(t, b) + ' is missing: run build.bat first');
const healthy = path.join(work, 'healthy'), found = path.join(work, 'found'), started = Date.now(), over = () => Date.now() - started > 540000;
fs.mkdirSync(found, { recursive: true });
function run(t, b, args) {
    return new Promise(done => {
        let text = '';
        const p = spawn(exe(t, b), args, { windowsHide: true, timeout: 460000 });   // the program itself ends after 420 s
        p.stdout.on('data', d => { text += d; }); p.stderr.on('data', d => { text += d; });
        p.on('error', e => done({ code: 2, text: String(e) })); p.on('close', code => done({ code, text }));
    });
}
function makeHealthy() {                                   // 24 made banks and the made SF2 files, converted by the programs' own converter
    fs.rmSync(healthy, { recursive: true, force: true }); fs.mkdirSync(healthy, { recursive: true });
    const made = path.join(work, 'made'), must = (what, r) => { if (r.status !== 0) end(2, `ERROR ${what}: exit ${r.status} ${(r.stdout || '').slice(-200)}`); };
    fs.rmSync(made, { recursive: true, force: true });
    const opt = { encoding: 'utf8', windowsHide: true };
    must('healthy files', spawnSync(exe('dls', builds[0]), ['healthy', healthy, '24'], { ...opt, timeout: 60000 }));
    must('make-test-sf2.js', spawnSync(process.execPath, [path.join(v2, 'tools', 'make-test-sf2.js'), 'write', made], { ...opt, timeout: 60000 }));
    let n = 0;
    for (const f of fs.readdirSync(made)) if (/\.sf2$/.test(f) && spawnSync(exe('dls', builds[0]), ['convert', path.join(made, f), path.join(healthy, 'sf2-' + f.replace(/sf2$/, 'dls'))], { ...opt, timeout: 60000 }).status === 0) ++n;
    if (!n) end(2, 'ERROR no SF2 file was converted');
}
const place = t => { const m = [...t.matchAll(/#\d+ 0x[0-9a-f]+ in (\S+) .*?([\w.]+:\d+)/g)].find(x => /eas_|dls|sf2|sv_|sonivox|small|bridge/.test(x[2])); return m ? m[1] + ' ' + m[2] : ''; };
const seen = new Map();
function collect(t, b, text, name) {                       // every fault in a program's output; returns the first new one's key
    for (const m of text.matchAll(/^(UNDEFINED|WRONG|CRASH|HANG) (?:case=(-?\d+))?(.*)$/gm)) {
        const sort = m[1] === 'CRASH' ? ((text.match(/ERROR: AddressSanitizer: (\S+)/) || [])[1] || '') + ' ' + (place(text) || m[3]) : m[1] === 'WRONG' ? (m[3].match(/sig=([^(]*)/) || ['', m[3]])[1] : m[3];
        const key = `${t} ${b} ${m[1]} ${sort.trim()}`.replace(/\d+ bytes/, 'N bytes').replace(/region \d+/, 'region N').replace(/instrument \d+/, 'instrument N'), old = seen.get(key);
        if (old) { old.count++; continue; }
        seen.set(key, { t, b, count: 1, number: name || m[2] });
    }
}
(async () => {
    const planted = { read: { asan: /heap-buffer-overflow/, ub: /CRASH/ }, write: { asan: /heap-buffer-overflow/, ub: /CRASH/ }, undefined: { ub: /UNDEFINED .*add_overflow.*dlsfuzz/ }, hang: { asan: /HANG case=0/, ub: /HANG case=0/ }, list: { asan: /WRONG.*no end/, ub: /WRONG.*no end/ } };
    for (const b of builds) {
        if (tests.includes('dls')) {
            for (const k of Object.keys(planted)) if (planted[k][b]) { const r = await run('dls', b, ['plant', k]); if (!planted[k][b].test(r.text)) end(2, `ERROR ${b}: the planted fault "${k}" was not reported (exit ${r.code}): ${r.text.slice(0, 300)}`); }
            const r = await run('dls', b, ['file', path.join(work, 'no-such-file.dls')]); if (r.code !== 2 || !/RESULT: ERROR/.test(r.text)) end(2, `ERROR ${b}: a missing file did not give ERROR`);
        }
        if (tests.includes('dll') || tests.includes('start')) { const r = await run('start', b, ['plant']); if (!/CRASH.*ends-the-program/.test(r.text)) end(2, `ERROR ${b}: the planted fault of the small readers was not reported`); }
    }
    const checks = [];
    if (tests.includes('dls')) {
        makeHealthy();
        const names = spawnSync(exe('dls', builds[0]), ['names'], { encoding: 'utf8', windowsHide: true, timeout: 20000 }).stdout.split(/\r?\n/).filter(Boolean);
        if (names.length < 20) end(2, 'ERROR the list of known files is missing');
        for (const b of builds) { for (const n of names) checks.push({ t: 'dls', b, args: ['known', n], name: n }); for (const n of fs.readdirSync(healthy)) checks.push({ t: 'dls', b, args: ['file', path.join(healthy, n)], name: n }); }
    }
    for (const t of tests) if (t !== 'dls') for (const b of builds) checks.push({ t, b, args: [t, 'known', work], name: t });
    let bad = 0, broken = ''; const total = checks.length;
    await Promise.all([1, 2, 3, 4].map(async () => { for (let k; (k = checks.shift());) {
        const r = await run(k.t, k.b, k.args), refused = /^refused/m.test(r.text);
        collect(k.t, k.b, r.text, k.name);
        if (r.code === 2) broken = `${k.name} ${k.b}: ${r.text.slice(-200)}`;
        else if (r.code !== 0 || refused || /^UNDEFINED/m.test(r.text)) { bad++; console.log(`KNOWN FILE ${k.b} ${k.name}: exit ${r.code}${refused ? ' refused' : ''} ${((r.text.match(/^(WRONG|CRASH|HANG|UNDEFINED).*/m) || [''])[0]).slice(0, 300)}`); }
    } }));
    console.log(`Planted faults reported; ${total - bad} of ${total} known and healthy files as they should be.`);
    const blocks = [], cases = Number(casesText), first = Number(firstText || 0), size = Math.max(50, Math.ceil(cases / 4)), totals = {};
    for (const t of tests) for (const b of builds) for (let at = first; at < first + cases; at += size) blocks.push({ t, b, from: at, to: Math.min(at + size, first + cases) });
    await Promise.all([1, 2, 3, 4].map(async () => { for (let k; (k = blocks.shift());) {
        if (over()) { broken = `${k.t} ${k.b} from ${k.from}: no time left`; break; }
        const count = String(k.to - k.from), t0 = Date.now(), x = await run(k.t, k.b, k.t === 'dls' ? ['run', healthy, seedText, count, String(k.from)] : [k.t, 'run', work, seedText, count, String(k.from)]);
        const t = totals[k.t + ' ' + k.b] = totals[k.t + ' ' + k.b] || { cases: 0, loaded: 0, slowest: 0, seconds: 0 };
        t.seconds += (Date.now() - t0) / 1000;
        collect(k.t, k.b, x.text);
        const c = x.text.match(/DONE cases=(\d+) loaded=(\d+) slowest=([\d.]+)/);
        if (c) { t.cases += +c[1]; t.loaded += +c[2]; t.slowest = Math.max(t.slowest, +c[3]); continue; }
        const stop = x.text.match(/^(?:CRASH|HANG) case=(\d+)/m);   // ended early: go on after the case that ended it
        if (stop && +stop[1] >= k.from && +stop[1] < k.to) { t.cases += +stop[1] - k.from + 1; if (+stop[1] + 1 < k.to) blocks.unshift({ ...k, from: +stop[1] + 1 }); }
        else broken = `${k.t} ${k.b} from ${k.from}: exit ${x.code} ${x.text.slice(-200)}`;
    } }));
    for (const v of seen.values()) if (v.t === 'dls' && /^\d+$/.test(v.number)) await run('dls', v.b, ['save', healthy, seedText, v.number, path.join(found, `${seedText}-${v.number}.dls`)]);
    const lines = [];
    for (const [n, t] of Object.entries(totals)) { lines.push(`${n}: ${t.cases} cases, ${t.loaded} loaded, slowest ${t.slowest} s, ${Math.round(t.seconds)} s`); if (n[0] === 'd' && !t.loaded) broken = broken || n + ': nothing loaded'; }
    for (const [k, v] of [...seen].sort((a, b) => b[1].count - a[1].count)) lines.push(`FOUND ${v.count} x ${k} (first: ${v.number})`.slice(0, 300));
    if (broken) lines.push('NOT RUN ' + broken);
    fs.writeFileSync(path.join(work, `result-${seedText}.txt`), lines.join('\n') + '\n');
    console.log(lines.join('\n'));
    if (broken) end(2, 'ERROR a part did not run');
    end(seen.size || bad ? 1 : 0, seen.size || bad ? 'FAIL' : 'PASS');
})();

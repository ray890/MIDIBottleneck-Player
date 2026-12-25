// Builds and runs large_block_test.c on this Windows PC, then again with planted faults in a copy of eas_hostmm.c, which must all fail.
//   node large_block_run.js            (needs the Visual Studio build tools; run from anywhere)
// On Linux, one line from this folder (with S=../../../../android/third_party/sonivox):
//   gcc -O2 -w -pthread -DMIDIBN_MAP_LARGE_BLOCKS -DUNIFIED_DEBUG_MESSAGES -I$S/host_src -I$S/stubs large_block_test.c -o /tmp/lbt && timeout 60 /tmp/lbt
// Exit code: 0 all as expected, 1 not, 2 ERROR (could not build or run).
'use strict';
const fs = require('fs'), os = require('os'), path = require('path'), { spawnSync } = require('child_process');
const vcvars = process.argv[2] || 'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/vcvars64.bat';
const v2 = path.join(__dirname, '../../../..'), son = path.join(v2, 'android/third_party/sonivox'), src = path.join(son, 'host_src/eas_hostmm.c');
for (const f of [vcvars, src]) if (!fs.existsSync(f)) { console.log('RESULT ERROR missing: ' + f); process.exit(2); }
const text = fs.readFileSync(src, 'utf8').replace(/\r\n/g, '\n');
const plants = [
    ['none', '', '', 0],
    ['a mapped block is given to free', 'if (p != NULL && MIDIBN_UnmapBlock(p))', 'if (0)', 1],
    ['the wait does not know of the block', 'midibnMapPending++;', '', 1],
    ['no ordinary way when the system refuses', 'if (mapped != NULL)\n            return mapped;', 'return mapped;', 1],
    ['the head is not counted in the size', '(size + MIDIBN_MAP_HEAD + page - 1)', '(size + page - 1)', 1],
    ['large blocks not mapped at all', 'if (size >= MIDIBN_MAP_FROM)', 'if (0)', 1],
];
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'large-block-'));
let bad = 0;
function all() {
    for (const [name, from, to, want] of plants) {
        if (from && text.split(from).length !== 2) { console.log(`RESULT ERROR plant "${name}": its text is not in the source exactly once`); process.exitCode = 2; return; }
        fs.writeFileSync(path.join(dir, 'hostmm_planted.c'), from ? text.replace(from, () => to) : text);
        const inc = [dir, path.join(son, 'host_src'), path.join(son, 'stubs'), path.join(v2, 'synths/win-integrated/shim')].map(d => `/I"${d}"`).join(' ');
        const bat = path.join(dir, 'b.cmd');
        fs.writeFileSync(bat, `@call "${vcvars}" >nul\r\n@cd /d "${dir}"\r\n@cl /nologo /O2 /W0 /DMIDIBN_MAP_LARGE_BLOCKS /DUNIFIED_DEBUG_MESSAGES /DHOSTMM="""hostmm_planted.c""" ${inc} "${path.join(__dirname, 'large_block_test.c')}" /Fe:t.exe\r\n`);
        const c = spawnSync('cmd.exe', ['/d', '/c', bat], { encoding: 'utf8', timeout: 120000 });
        if (c.status !== 0) { console.log('RESULT ERROR build: ' + (c.stdout || '') + (c.stderr || '') + (c.error || '')); process.exitCode = 2; return; }
        const r = spawnSync(path.join(dir, 't.exe'), [], { encoding: 'utf8', timeout: 60000 });
        if (r.error || r.status === null || !/^RESULT /m.test(r.stdout)) { console.log(`RESULT ERROR run "${name}": no result, exit ${r.status} ${r.error || ''}\n${r.stdout}`); process.exitCode = 2; return; }
        const ok = r.status === want;
        if (!ok) ++bad;
        console.log(`${ok ? 'as expected' : 'NOT AS EXPECTED'}: planted fault: ${name}; ${r.stdout.match(/^RESULT .*/m)[0].trim()}${want && ok ? ' (' + r.stdout.match(/^FAIL .*/m)[0].trim() + ')' : ''}`);
        if (!ok) console.log(r.stdout);
        fs.rmSync(path.join(dir, 't.exe'), { force: true });
    }
    console.log(`RESULT ${bad ? 'FAIL' : 'OK'} ${plants.length} builds, ${bad} not as expected`);
    process.exitCode = bad ? 1 : 0;
}
try { all(); } finally { fs.rmSync(dir, { recursive: true, force: true }); }

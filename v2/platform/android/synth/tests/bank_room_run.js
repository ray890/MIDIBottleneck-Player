// Makes the made-up soundfonts for midibn-bank-room-tests in a temporary folder, runs the program on them, and removes the folder. Node only.
//   node bank_room_run.js <midibn-bank-room-tests program>
// Exit code: the program's own (0 OK, 1 FAIL, 2 ERROR); 2 when the program or a file is missing or it did not end within 5 minutes.
'use strict';
const fs = require('fs'), os = require('os'), path = require('path'), { spawnSync } = require('child_process');
const exe = process.argv[2], tools = path.join(__dirname, '../../../../tools');
if (!exe || !fs.existsSync(exe)) { console.log('RESULT ERROR program missing: ' + exe); process.exit(2); }
const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'bank-room-'));
let code = 2;
try {
    const make = (tool, name, ...args) => {
        const r = spawnSync(process.execPath, [path.join(tools, tool), path.join(dir, name), ...args], { encoding: 'utf8', timeout: 60000 });
        if (r.status !== 0) throw new Error(`${tool} ${name}: ${r.stderr || r.error}`);
    };
    make('make-multi-sf2.js', 'a.sf2', '0', '60000');      // 15 MB, 129 instruments
    make('make-multi-sf2.js', 'b.sf2', '0', '60001');      // 15 MB
    make('make-multi-sf2.js', 'c.sf2', '1', '60000');      // 30 MB, 257 instruments
    make('make-big-sf2.js', 'big.sf2', '44');              // 48 MB in one instrument
    make('make-big-sf2.js', 'bigdls.sf2', '92');           // 96 MB, turned into DLS files by the program
    const r = spawnSync(exe, [dir], { stdio: 'inherit', timeout: 300000 });
    if (r.error || r.status === null) console.log('RESULT ERROR ' + (r.error || 'ended by ' + r.signal)); else code = r.status;
} catch (e) { console.log('RESULT ERROR ' + e.message); }
finally { fs.rmSync(dir, { recursive: true, force: true }); }
process.exit(code);

// Builds Sonivox with engine_sound_test.c on this Windows PC, 64-bit and 32-bit, and runs it; then again with each repair taken out (planted
// faults), which must fail.   node engine_sound_run.js [--as-is] [folder of the sonivox sources]
// --as-is: no planted faults (to look at an older copy of the sources). Exit code: 0 all as expected, 1 not, 2 ERROR (could not build or run).
'use strict';
const fs = require('fs'), os = require('os'), path = require('path'), { spawnSync } = require('child_process');
const args = process.argv.slice(2), asIs = args.includes('--as-is'), folder = args.find((a) => !a.startsWith('--'));
const v2 = path.join(__dirname, '../../../..'), son = path.resolve(folder || path.join(v2, 'android/third_party/sonivox'));
const vc = 'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/', shim = path.join(v2, 'synths/win-integrated/shim');
const error = (s) => { console.log('RESULT ERROR ' + s); process.exit(2); };
for (const f of [vc + 'vcvars64.bat', path.join(son, 'lib_src/eas_wtengine.c'), path.join(shim, 'c_compat.h')]) if (!fs.existsSync(f)) error('missing: ' + f);
// recorded from the 32-bit build of the sources before the two repairs of an earlier change (12-23)
const want = { WANT_SEASHORE: '0x49da6663ul', WANT_HELICOPTER: '0xf014ca59ul', WANT_GUNSHOT: '0x65154089ul', WANT_SONG0: '0x898507f6ul', WANT_SONG1: '0x45880113ul', WANT_SONGWET: '0x41f13863ul', WANT_FILTER: '0xc2d3bd39ul' };
const E = 'lib_src/eas_wtengine.c', S = 'lib_src/eas_wtsynth.c', V = 'lib_src/eas_voicemgt.c', R = 'lib_src/eas_reverb.c';
const runs = [['x64', 'none', '', '', '', 0], ['x86', 'none', '', '', '', 0]];
if (!asIs) runs.push(
    ['x64', 'the noise state is not cut to 32 bits', E, '(int32_t)(uint32_t) (pWTVoice->loopEnd) >> 18;\n            pWTVoice->phaseFrac', '(EAS_I32) (pWTVoice->loopEnd) >> 18;\n            pWTVoice->phaseFrac', 1],
    ['x64', 'the filter runs at half the output rate', S, 'fc >= MIDIBN_SV_FILTER_PASS_FROM * fs', 'fc >= 9 * fs', 1],
    ['x64', 'the band passes the sound at full level', S, 'pIntFrame->frame.fb02 = (float) pow(10.0, -resonance_dB / 40.0);   /* the filter', 'pIntFrame->frame.fb02 = 1.0f;   /* the filter', 1],
    ['x64', 'the band begins too low', S, '#define MIDIBN_SV_FILTER_PASS_FROM 0.495', '#define MIDIBN_SV_FILTER_PASS_FROM 0.4', 1],
    ['x64', 'a layer of a note ends the layers before it', V, 'if (pVoiceMgr->midibnStealRule != 1 && MIDIBN_OF_THIS_NOTE', 'if (0 && MIDIBN_OF_THIS_NOTE', 1],
    ['x64', 'a voice taken over keeps the mark of a release sound', V, 'VOICE_FLAG_MIDIBN_RELEASE_TRIGGER |   /* a new note', '0 |   /* a new note', 1],
    ['x64', 'the reverb keeps the old music while it is off', R, 'if (!midibnWasActive &&', 'if (0 &&', 1],
    ['x64', 'a new room is loaded in the next block', R, 'if (p->m_nNextRoom != p->m_nCurrentRoom)', 'if (0)', 1]);
const inc = ['host_src', 'lib_src', 'stubs'], dir = fs.mkdtempSync(path.join(os.tmpdir(), 'engine-sound-'));
function change(file, from, to, all) {
    const t = fs.readFileSync(file, 'utf8'), n = t.split(from).length - 1;
    if (all ? n < 1 : n !== 1) throw new Error(`"${from}" stands ${n} times in ${path.basename(file)}`);
    fs.writeFileSync(file, t.split(from).join(to));
}
let bad = 0, code = 2;
try {
    for (const [arch, name, file, from, to, expect] of runs) {
        const w = path.join(dir, 'w'); fs.rmSync(w, { recursive: true, force: true });
        for (const d of inc) fs.cpSync(path.join(son, d), path.join(w, d), { recursive: true });
        if (arch === 'x64') {   // the 64-bit changes of synths/win-integrated/sonivox.cmake
            for (const t of ['long EAS_RESULT', 'long EAS_STATE', 'unsigned long EAS_U32', 'long EAS_I32', 'long EAS_LONG'])
                change(path.join(w, 'host_src/eas_types.h'), 'typedef ' + t, 'typedef ' + t.replace('long', '__int64'));
            const m = path.join(w, 'lib_src/eas_mixer.c');
            change(m, 'sizeof(long)', 'sizeof(EAS_I32)', true); change(m, 'long *pInputBuffer', 'EAS_I32 *pInputBuffer'); change(m, 'long s;', 'EAS_I32 s;'); change(m, '(long) nGain', '(EAS_I32) nGain');
            change(path.join(w, 'lib_src/eas_mixer.h'), 'long *pInputBuffer', 'EAS_I32 *pInputBuffer');
        }
        if (file) change(path.join(w, file), from, to);
        const defs = 'UNIFIED_DEBUG_MESSAGES EAS_WT_SYNTH NUM_OUTPUT_CHANNELS=2 _SAMPLE_RATE_22050 MAX_SYNTH_VOICES=65535 _16_BIT_SAMPLES _FILTER_ENABLED DLS_SYNTHESIZER _REVERB_ENABLED _CRT_SECURE_NO_WARNINGS'
            .split(' ').concat(Object.entries(want).map(([k, v]) => k + '=' + v)).map((d) => '/D' + d).join(' ');
        const rsp = path.join(w, 'cl.rsp'), q = (p) => `"${p.replace(/\\/g, '/')}"`;
        fs.writeFileSync(rsp, ['/nologo /O2 /W0 /MP2', defs, '/FI' + q(path.join(shim, 'c_compat.h')), ...inc.map((d) => '/I' + q(path.join(w, d))), '/I' + q(shim),
            ...['lib_src', 'host_src'].flatMap((d) => fs.readdirSync(path.join(w, d)).filter((f) => f.endsWith('.c')).map((f) => q(path.join(w, d, f)))),
            q(path.join(__dirname, '../sonivox_midi_stream.c')), q(path.join(__dirname, 'engine_sound_test.c')), '/Fet.exe'].join('\r\n'));
        fs.writeFileSync(path.join(w, 'b.cmd'), `@call "${vc}vcvars${arch === 'x64' ? '64' : '32'}.bat" >nul\r\n@cd /d "${w}"\r\n@cl @cl.rsp\r\n`);
        const c = spawnSync('cmd.exe', ['/d', '/c', path.join(w, 'b.cmd')], { encoding: 'utf8', timeout: 240000 });
        if (c.status !== 0) throw new Error('build: ' + (c.stdout || '').split('\n').filter((l) => /error/i.test(l)).slice(0, 5).join('\n') + (c.stderr || '') + (c.error || ''));
        const r = spawnSync(path.join(w, 't.exe'), [], { encoding: 'utf8', timeout: 60000 }), last = ((r.stdout || '').match(/^RESULT (?!ERROR).*/m) || [])[0];
        if (r.error || !last) throw new Error(`run "${name}": no result, exit ${r.status} ${r.error || ''}\n${r.stdout}`);
        const ok = r.status === expect; if (!ok) bad++;
        const first = (r.stdout.match(/^FAIL .*/m) || [''])[0].trim();
        console.log(`${ok ? 'as expected' : 'NOT AS EXPECTED'} ${arch} planted fault: ${name}; ${last.trim()}${expect && ok ? ' (' + first + ')' : ''}`);
        if (!ok || asIs) console.log(r.stdout.trim());
    }
    console.log(`RESULT ${bad ? 'FAIL' : 'OK'} ${runs.length} builds, ${bad} not as expected`); code = bad ? 1 : 0;
} catch (e) { console.log('RESULT ERROR ' + e.message); code = 2; }
finally { fs.rmSync(dir, { recursive: true, force: true }); }
process.exitCode = code;

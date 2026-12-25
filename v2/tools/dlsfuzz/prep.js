// copies Sonivox for a 64-bit Windows build with the replacements of v2/synths/win-integrated/sonivox.cmake (its
// midibn_patch_file lines; keep the two the same).   node prep.js <sonivox folder> <new folder>
// Or takes the reader of a DLL's functions out of kdmapi_midi_output.cpp, for small.cpp.   node prep.js dll <kdmapi_midi_output.cpp> <new .h file>
'use strict';
const fs = require('fs'), path = require('path');
if (process.argv[2] === 'dll') {
  const [from, to] = process.argv.slice(3), fail = m => { console.log('RESULT: ERROR ' + m); process.exit(2); };
  if (!from || !to || !fs.existsSync(from)) fail('usage: node prep.js dll <kdmapi_midi_output.cpp> <new .h file>');
  const t = fs.readFileSync(from, 'latin1').replace(/\r\n/g, '\n'), limit = t.includes('kKdmApiScanMaxBytes');
  const exact = /\nbool read_exact\([\s\S]*?\n}\n/.exec(t), reader = /\nstruct PeSection[\s\S]*?\nbool exports_kdmapi_from\([\s\S]*?\n}\n/.exec(t);
  const max = /const uint64_t kKdmApiScanMaxBytes = [^;]*;/.exec(fs.readFileSync(from.replace(/\.cpp$/, '.h'), 'latin1'));
  if (!limit || !exact || !reader || !max) fail('the reader is no longer where prep.js looks for it in ' + from);
  fs.writeFileSync(to, '#pragma once\n#include <windows.h>\n#include <algorithm>\n#include <cstdint>\n#include <cstring>\n#include <vector>\nnamespace dllreader {\n' + max[0] + exact[0] + reader[0] + '}\n', 'latin1');
  process.exit(0);
}
const [src, dst] = process.argv.slice(2);
if (!src || !dst || !fs.existsSync(src)) { console.log('RESULT: ERROR usage: node prep.js <sonivox folder> <new folder>'); process.exit(2); }
for (const d of ['lib_src', 'host_src', 'stubs']) fs.cpSync(path.join(src, d), path.join(dst, d), { recursive: true });
const d1 = ['lib_src/eas_mixer.c'];   // sonivox.cmake keeps replacements here whose text is gone; it skips them too
function patch(file, pairs) {
  const p = path.join(dst, file);
  let t = fs.readFileSync(p, 'latin1');
  for (const [a, b] of pairs) {
    if (!t.includes(a)) { if (d1.includes(file)) continue; console.log(`RESULT: ERROR ${file} no longer holds "${a}"`); process.exit(2); }
    t = t.split(a).join(b);
  }
  fs.writeFileSync(p, t, 'latin1');
}
patch('host_src/eas_types.h', [['typedef long EAS_RESULT;', 'typedef __int64 EAS_RESULT;'], ['typedef long EAS_STATE;', 'typedef __int64 EAS_STATE;'],
  ['typedef unsigned long EAS_U32;', 'typedef unsigned __int64 EAS_U32;'], ['typedef long EAS_I32;', 'typedef __int64 EAS_I32;'], ['typedef long EAS_LONG;', 'typedef __int64 EAS_LONG;']]);
patch('lib_src/eas_mixer.c', [['sizeof(long)', 'sizeof(EAS_I32)'], ['long *pInputBuffer', 'EAS_I32 *pInputBuffer'], ['long l, r, peak;', 'EAS_I32 l, r, peak;'],
  ['long s;', 'EAS_I32 s;'], ['(long) nGain', '(EAS_I32) nGain']]);
patch('lib_src/eas_mixer.h', [['long *pInputBuffer', 'EAS_I32 *pInputBuffer']]);

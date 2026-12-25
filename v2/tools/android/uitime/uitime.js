// Builds midibn-ui-tests-timed: a copy of v2/tests/ui_tests.cpp in which every part called by main() prints how long it
// took ("PART <name> wall_ms cpu_ms" on stderr), with the same compiler and link commands as midibn-ui-tests.
// Nothing in the source tree is changed; the copy and the program go into the build folder.
// usage: node uitime.js <ninja build folder that already built midibn-ui-tests>
// env NINJA: path of ninja.exe (default: the Android SDK's).
'use strict';
const fs = require('fs');
const path = require('path');
const cp = require('child_process');

function die(message) { console.log('UITIME: ERROR ' + message); process.exit(2); }

const build = process.argv[2];
if (!build) die('usage: node uitime.js <build folder>');
if (!fs.existsSync(path.join(build, 'build.ninja'))) die('no build.ninja in ' + build);
const source = path.join(__dirname, '..', '..', '..', 'tests', 'ui_tests.cpp');
const ninja = process.env.NINJA || 'D:/Android/Sdk/cmake/3.22.1/bin/ninja.exe';

const lines = fs.readFileSync(source, 'utf8').split(/\r?\n/);
const main = lines.findIndex(l => /^int main\(/.test(l));
if (main < 0) die('no main() in ' + source);
let parts = 0;
for (let i = main; i < lines.length; ++i) {
    let m = lines[i].match(/^    (test_\w+)\(\);$/);
    if (m) { lines[i] = '    uitime("' + m[1] + '", [] { ' + m[1] + '(); });'; ++parts; continue; }
    m = lines[i].match(/^    for \(int i = 0; i < 2; \+\+i\) (test_display_file\(.*\));$/);
    if (m) { lines[i] = '    uitime("test_display_file", [] { for (int i = 0; i < 2; ++i) ' + m[1] + '; });'; ++parts; }
}
if (parts < 10) die('only ' + parts + ' parts found in main()');
// The helper goes before the anonymous namespace's end, which is the last "} // namespace" above main.
let end = -1;
for (let i = main; i >= 0; --i) if (lines[i] === '} // namespace') { end = i; break; }
if (end < 0) die('no "} // namespace" above main()');
lines.splice(end, 0,
    'template <typename F> void uitime(const char* name, F f)',
    '{',
    '    timespec w0, w1, c0, c1;',
    '    clock_gettime(CLOCK_MONOTONIC, &w0); clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0);',
    '    f();',
    '    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1); clock_gettime(CLOCK_MONOTONIC, &w1);',
    '    std::fprintf(stderr, "PART %s %.1f %.1f\\n", name, (w1.tv_sec - w0.tv_sec) * 1e3 + (w1.tv_nsec - w0.tv_nsec) / 1e6,',
    '        (c1.tv_sec - c0.tv_sec) * 1e3 + (c1.tv_nsec - c0.tv_nsec) / 1e6);',
    '}');
const split = fs.readFileSync(path.join(__dirname, 'split.inc'), 'utf8').split(/\r?\n/);
const at = lines.indexOf('    g_dir = argc > 1 ? argv[1] : "v2/harness/expected/ui";');
if (at < 0) die('main() has no g_dir line');
lines.splice(at, 0, '    if (argc > 1 && std::strcmp(argv[1], "--split") == 0) return uitime_split();');
let close = -1;
for (let i = lines.findIndex(l => /^int main\(/.test(l)); i >= 0; --i) if (lines[i] === '} // namespace') { close = i; break; }
lines.splice(close, 0, ...split);
lines.unshift('#include <time.h>');
const copy = path.resolve(build, 'ui_tests_timed.cpp').replace(/\\/g, '/');
fs.writeFileSync(copy, lines.join('\n'));

const listed = cp.execFileSync(ninja, ['-C', build, '-t', 'commands', 'midibn-ui-tests'], { encoding: 'utf8', maxBuffer: 1 << 26, timeout: 120000 }).split(/\r?\n/);
let compile = listed.find(l => / -c \S*tests\/ui_tests\.cpp\s*$/.test(l));
let link = listed.find(l => / -o midibn-ui-tests( |$)/.test(l));
if (!compile || !link) die('compile or link command not found (' + !!compile + ', ' + !!link + ')');
const object = compile.match(/ -o (\S+ui_tests\.cpp\.o) /);
if (!object) die('object name not found');
compile = compile.replace(/ -MD -MT \S+ -MF \S+/, '').replace(object[1], 'ui_tests_timed.o').replace(/ -c \S+\s*$/, ' -I' +
    path.dirname(path.resolve(source)).replace(/\\/g, '/') + ' -c ' + copy);
link = link.replace(object[1], 'ui_tests_timed.o').replace(' -o midibn-ui-tests', ' -o midibn-ui-tests-timed')
    .replace(/^.*?&& /, '').replace(/ && (cd \.|:)\s*"?$/, '');
for (const command of [compile, link]) {
    const r = cp.spawnSync(command, { cwd: build, shell: true, encoding: 'utf8', timeout: 480000 });
    if (r.status !== 0) die('command failed (' + r.status + '): ' + (r.stderr || r.stdout).slice(0, 2000));
}
console.log('UITIME: built ' + path.join(build, 'midibn-ui-tests-timed') + ' with ' + parts + ' timed parts');

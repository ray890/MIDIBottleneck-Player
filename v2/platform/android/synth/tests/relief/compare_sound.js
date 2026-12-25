// compares two result files of midibn-sound-compare, block by block.   node compare_sound.js <old> <new>
// Exit code 0 = every case identical, 1 = differences (listed), 2 = could not compare (RESULT: ERROR).
const fs = require('fs');
function stop(why) { console.log('RESULT: ERROR ' + why); process.exit(2); }
function read(path) {
  let text;
  try { text = fs.readFileSync(path, 'utf8'); } catch (e) { stop('cannot read ' + path); }
  const cases = new Map();
  for (const line of text.split('\n')) {
    if (!line) continue;
    const [name, loud, sums] = line.split('\t');
    if (!sums || sums.length % 8 || cases.has(name)) stop('not a result file: ' + path);
    cases.set(name, { loud: Number(loud), sums });
  }
  if (!cases.size) stop('no cases in ' + path);
  return cases;
}
if (process.argv.length !== 4) stop('usage: compare_sound.js <old> <new>');
const a = read(process.argv[2]), b = read(process.argv[3]);
if (a.size !== b.size) stop(`${a.size} cases against ${b.size}`);
let same = 0, different = 0, blocks = 0;
const groups = new Map();
for (const [name, x] of a) {
  const y = b.get(name);
  if (!y || y.sums.length !== x.sums.length) stop('the case is missing or has another length: ' + name);
  if (x.loud === 0) stop('silent, so it proves nothing: ' + name);
  const n = x.sums.length / 8;
  blocks += n;
  let first = -1, count = 0;
  for (let i = 0; i < n; i++) if (x.sums.substr(i * 8, 8) !== y.sums.substr(i * 8, 8)) { if (first < 0) first = i; count++; }
  if (first < 0) { same++; continue; }
  different++;
  const m = /^(\S+?)\d* rule=(\d)/.exec(name), key = `${m[1]}, rule ${m[2]}`;
  const g = groups.get(key) || { cases: 0, example: '' };
  g.cases++;
  if (!g.example) g.example = `${name}: first at block ${first}, ${count} of ${n} blocks`;
  g.most = Math.max(g.most || 0, count);
  groups.set(key, g);
}
for (const [key, g] of groups) console.log(`  DIFFERENT ${key}: ${g.cases} case(s), at most ${g.most} blocks, e.g. ${g.example}`);
console.log(`RESULT: ${different ? 'DIFFERENT' : 'IDENTICAL'} (${same} cases identical, ${different} different, ${blocks} blocks)`);
process.exit(different ? 1 : 0);

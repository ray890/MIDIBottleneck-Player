// ab-sum.js <ab output folder> : table of processor seconds per thread, old (base) against new, from the rounds ab.sh made.
// Each cell: median (lowest to highest). "clear" only when every new run is outside the range of the old runs. Exit 2 = ERROR.
const fs = require('fs'), path = require('path');
const dir = process.argv[2];
if (!dir || !fs.existsSync(dir)) { console.log('ERROR usage: node ab-sum.js <ab output folder>'); process.exit(2); }
const data = {}, facts = [], rounds = { base: new Set(), new: new Set() };
for (const d of fs.readdirSync(dir).sort()) {
  const m = d.match(/^(base|new)(\d+)$/), f = path.join(dir, d, 'summary.txt');
  if (!m) continue;
  if (!fs.existsSync(f)) { console.log('NOT RUN ' + d + ' (no summary)'); continue; }
  let out = '';
  for (const line of fs.readFileSync(f, 'utf8').split(/\r?\n/)) {
    const h = line.match(/^(.+?) \| lag now\/max (.+)$/);
    if (h) { out = h[1]; facts.push(d + ' ' + out + ': ' + (line.match(/sent\/dropped [\d,]+\s*\/\s*[\d,]+/) || ['no count'])[0] + ', lag now/max ' + h[2].split(' |')[0] + ', ' + (line.match(/played [\d.]+ s/) || [''])[0]); continue; }
    if (/NOT RUN/.test(line)) { console.log(d + ': ' + line); continue; }
    if (!/processor time by thread/.test(line) || !out) continue;
    rounds[m[1]].add(m[2]);
    const list = line.slice(line.indexOf('):') + 2);
    for (const t of list.split(',')) {
      const x = t.trim().match(/^(.*) ([\d.]+) s$/); if (!x) continue;
      // the sending thread and the Synth app's receiving thread have changing names
      const name = x[1].replace(/^Thread-\d+$/, 'sending').replace(/^MIDI bottleneck$/, 'sending').replace(/Synth app Thread-\d+/, 'Synth app intake');
      const k = out + ' | ' + name; ((data[k] ||= { base: {}, new: {} })[m[1]])[m[2]] = Math.max(Number(x[2]), (data[k][m[1]][m[2]] || 0));
    }
  }
}
if (!rounds.base.size || !rounds.new.size) { console.log('ERROR no complete old and new run in ' + dir); process.exit(2); }
const med = a => { const s = [...a].sort((x, y) => x - y), n = s.length; return n % 2 ? s[(n - 1) / 2] : (s[n / 2 - 1] + s[n / 2]) / 2; };
const cell = a => med(a).toFixed(2) + ' (' + Math.min(...a).toFixed(2) + ' to ' + Math.max(...a).toFixed(2) + ')';
console.log('runs: old ' + rounds.base.size + ', new ' + rounds.new.size + '; seconds of processor time, lower is better');
for (const k of Object.keys(data)) {
  const o = Object.values(data[k].base), n = Object.values(data[k].new);
  if (!o.length || !n.length || med(o) < 0.5) continue;
  const enough = o.length >= 3 && n.length >= 3, clear = Math.min(...n) > Math.max(...o) || Math.max(...n) < Math.min(...o);
  console.log(k + ' | ' + cell(o) + ' | ' + cell(n) + ' | ' + ((med(n) / med(o) - 1) * 100).toFixed(0) + ' % | ' + (!enough ? 'too few runs' : clear ? 'clear' : 'no measurable difference'));
}
console.log(facts.join('\n'));

// Makes the made-up song for rehearsing the phone profile (our own data, never made from the user's files).
//   node make-test-midi.js <out.mid> [burstEventsPerSecond=200000]
// 0-4 s quiet (2,000 events/s), 4-14 s burst, 14-20 s quiet. Note-on/note-off pairs over 15 channels, fixed sequence.
const fs = require('fs');
const out = process.argv[2];
const burst = Number(process.argv[3] || 200000);
if (!out || !(burst > 0)) { console.log('ERROR usage: node make-test-midi.js <out.mid> [burstEventsPerSecond]'); process.exit(2); }
const PPQN = 30000, TPS = 60000; // 120 bpm
const parts = [[0, 4, 2000], [4, 14, burst], [14, 20, 2000]];
const onTicks = [], offTicks = [];
for (const [a, b, r] of parts) { const pairs = Math.floor((b - a) * r / 2); for (let i = 0; i < pairs; i++) { const t = a * TPS + Math.floor(i * 2 * TPS / r); onTicks.push(t); offTicks.push(t + TPS / 10); } }
let seed = 14; const rnd = () => (seed = (seed * 48271) % 2147483647);
const notes = onTicks.map((t, i) => { let ch = i % 15; if (ch >= 9) ch++; return [ch, 36 + rnd() % 61, 40 + rnd() % 81]; });
const buf = Buffer.alloc((onTicks.length * 2 + 64) * 8);
let n = 0, last = 0, i = 0, j = 0;
const vlq = v => { const b = [v & 127]; while ((v >>= 7) > 0) b.unshift((v & 127) | 128); for (const x of b) buf[n++] = x; };
const ev = (t, ...x) => { vlq(t - last); last = t; for (const y of x) buf[n++] = y; };
ev(0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20);
while (j < offTicks.length) {
  if (i < onTicks.length && onTicks[i] <= offTicks[j]) { const [c, k, v] = notes[i]; ev(onTicks[i], 0x90 | c, k, v); i++; }
  else { const [c, k] = notes[j]; ev(offTicks[j], 0x80 | c, k, 0); j++; }
}
ev(last, 0xFF, 0x2F, 0);
const head = Buffer.from([0x4D, 0x54, 0x68, 0x64, 0, 0, 0, 6, 0, 0, 0, 1, PPQN >> 8, PPQN & 255, 0x4D, 0x54, 0x72, 0x6B, 0, 0, 0, 0]);
head.writeUInt32BE(n, 18);
fs.writeFileSync(out, Buffer.concat([head, buf.subarray(0, n)]));
console.log('OK ' + out + ': ' + (onTicks.length * 2) + ' events, ' + Math.round(n / 1048576 * 10) / 10 + ' MB');

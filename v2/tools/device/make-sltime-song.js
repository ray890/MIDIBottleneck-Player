// (12-02): our own dense test song for the shared MIDI In timing test (shared-live-timing.ps1).
// The dense song of make-dense-song.js (200 notes per second over 8 parts, channels 1-8, each note 0.6 s) plus a
// song-position clock every 100 ms on channel 15: CC 21 = index / 128, then CC 20 = index % 128 (position = index x 100 ms),
// so a listener on the player's output sees how far the player has got. Channel 16 stays free for the test's marker keys.
// Never made from the user's MIDI files; no randomness, same bytes every run.   Usage: node make-sltime-song.js <output.mid> [seconds]
const fs = require('fs');
const TPB = 480, TICK_MS = 500 / TPB;            // 120 bpm: 480 ticks per 500 ms
const msTick = ms => Math.round(ms / TICK_MS);
const vlq = n => { const o = [n & 0x7f]; n >>= 7; while (n) { o.unshift(0x80 | (n & 0x7f)); n >>= 7; } return o; };
const chunk = (id, data) => Buffer.concat([Buffer.from(id), Buffer.from([data.length >>> 24, data.length >>> 16 & 255, data.length >>> 8 & 255, data.length & 255]), Buffer.from(data)]);
const seconds = Number(process.argv[3] || 28);
const progs = [0, 4, 24, 46, 48, 52, 73, 80];
let seed = 12345; const rnd = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff;
const ev = [];                                    // [tick, order, bytes]
progs.forEach((p, i) => ev.push([0, 0, [0xC0 | i, p]]));
const endMs = seconds * 1000;
for (let ms = 0, k = 0; ms < endMs - 600; ms += 5, k++) {   // one note every 5 ms in turn across the parts = 200 notes per second
  const ch = k % 8, key = 36 + Math.floor(rnd() * 60), vel = 50 + Math.floor(rnd() * 70);
  ev.push([msTick(ms), 3, [0x90 | ch, key, vel]]); ev.push([msTick(ms + 600), 2, [0x80 | ch, key, 0]]);
}
for (let i = 0; i * 100 < endMs; i++) ev.push([msTick(i * 100), 1, [0xBE, 21, i >> 7, 0xBE, 20, i & 127]]);   // the clock first at its tick
ev.sort((a, b) => a[0] - b[0] || a[1] - b[1]);
const tr = []; let last = 0;
tr.push(0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20);      // tempo 500000 us per beat
for (const [t, , b] of ev) {
  if (b.length === 6) { tr.push(...vlq(t - last), ...b.slice(0, 3), 0, ...b.slice(3)); } else tr.push(...vlq(t - last), ...b);
  last = t;
}
tr.push(...vlq(msTick(endMs) - last), 0xFF, 0x2F, 0);
fs.writeFileSync(process.argv[2], Buffer.concat([chunk('MThd', [0, 0, 0, 1, TPB >> 8, TPB & 255]), chunk('MTrk', tr)]));
console.log(`wrote ${process.argv[2]}: ${seconds} s, ${ev.length} events`);

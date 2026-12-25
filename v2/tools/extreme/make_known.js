// usage: node make_known.js OUT.mid : a small made song with known numbers (2 tracks, a tempo change at beat 2)
'use strict';
const fs = require('fs'); const out = process.argv[2]; if (!out) { console.log('RESULT: ERROR usage: node make_known.js OUT.mid'); process.exit(2); }
const v = n => { const r = [n & 127]; while (n >>= 7) r.unshift(n & 127 | 128); return r; };
const trk = b => { b = [...b, 0, 255, 47, 0]; return [77, 84, 114, 107, b.length >>> 24, b.length >> 16 & 255, b.length >> 8 & 255, b.length & 255, ...b]; };
const bt = 480, a = [], c = [];
a.push(0, 255, 81, 3, 0x07, 0xA1, 0x20, ...v(2 * bt), 255, 81, 3, 0x03, 0xD0, 0x90);   // 500,000 then 250,000 us a beat from beat 2 (1.000 s)
c.push(0, 0xC0, 5, 0, 0xB0, 7, 100, ...v(4 * bt), 0x90, 60, 100, 0, 60, 100, 0, 64, 5);   // beat 4 = 1.500 s: three starts, two on one key
c.push(...v(bt), 0x80, 60, 0, 0, 60, 0, 0, 64, 0, 0, 0xE0, 0, 64, 0, 0xB0, 7, 100, 0, 7, 90);   // beat 5 = 1.750 s: releases, a bend, 2 controllers (one repeats)
fs.writeFileSync(out, Buffer.from([77, 84, 104, 100, 0, 0, 0, 6, 0, 1, 0, 2, bt >> 8, bt & 255, ...trk(a), ...trk(c)]));

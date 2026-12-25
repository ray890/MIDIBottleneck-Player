// copies a (generated) MIDI file and makes its last track's stated length 2 bytes too long, so the
// chunk runs past the end of the file; the repairing reading loads it. Also prints which track is the biggest.
// Usage: node damage-last-track.js <in.mid> <out.mid>      Ends with RESULT: OK, or RESULT: ERROR <why> (exit 2).
'use strict';
const fs = require('fs');
const [inp, out] = process.argv.slice(2);
if (!inp || !out) { console.log('RESULT: ERROR usage: node damage-last-track.js <in.mid> <out.mid>'); process.exit(2); }
if (!fs.existsSync(inp)) { console.log('RESULT: ERROR no such file: ' + inp); process.exit(2); }
const b = fs.readFileSync(inp);
if (b.toString('latin1', 0, 4) !== 'MThd') { console.log('RESULT: ERROR not a MIDI file'); process.exit(2); }
let pos = 8 + b.readUInt32BE(4), last = -1, n = 0, big = 0, bigLen = 0;
while (pos + 8 <= b.length) {
    const len = b.readUInt32BE(pos + 4);
    if (b.toString('latin1', pos, pos + 4) === 'MTrk') { last = pos; n++; if (len > bigLen) { bigLen = len; big = n; } }
    pos += 8 + len;
}
if (last < 0) { console.log('RESULT: ERROR no track found'); process.exit(2); }
b.writeUInt32BE(b.readUInt32BE(last + 4) + 2, last + 4);
fs.writeFileSync(out, b);
console.log(`tracks=${n} last_track_bytes=${b.readUInt32BE(last + 4) - 2} biggest_track=${big} (${bigLen} bytes)`);
console.log('RESULT: OK');

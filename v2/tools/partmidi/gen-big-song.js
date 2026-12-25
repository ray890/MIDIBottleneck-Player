// streaming test generator (generated songs only, never the user's files): the same seeded format-1
// song as gen-cut-song.js without --big (the same random sequence, event mix and encoding, so for equal --seed,
// --tracks and --events the two files are byte-identical), but written track by track in 16 MiB blocks, so songs
// of any size (hundreds of millions of events) can be made without holding them in memory. No reference files:
// compare a 32-bit cut load with the 64-bit build's --cut-tick load of the same tick.
// Usage: node gen-big-song.js <out.mid> [--seed S] [--tracks N] [--events E]   (E: events per track)
'use strict';
const fs = require('fs');

const args = process.argv.slice(2);
function opt(name, def) { const i = args.indexOf(name); return i >= 0 && i + 1 < args.length ? args[i + 1] : def; }
const out = args[0];
if (!out || out.startsWith('--')) { console.error('usage: node gen-big-song.js <out.mid> [options]'); process.exit(2); }
const seed = Number(opt('--seed', '1')) >>> 0;
const tracks = Number(opt('--tracks', '6'));
const events = Number(opt('--events', '20000'));
if (!(tracks >= 1 && tracks <= 65535) || !(events >= 0)) { console.error('bad --tracks or --events'); process.exit(2); }

let state = seed || 1;
function rand() {   // mulberry32, as gen-cut-song.js
    state = (state + 0x6D2B79F5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
function ri(n) { return Math.floor(rand() * n); }

const fd = fs.openSync(out, 'w');
let position = 0;
const block = Buffer.alloc(16 << 20);
let used = 0;
function flush() { if (used) { fs.writeSync(fd, block, 0, used, position); position += used; used = 0; } }
function put(b) { if (used >= block.length - 64) flush(); block[used++] = b; }
function vlq(v) {
    const b = [v & 0x7F];
    while ((v >>>= 7) > 0) b.unshift((v & 0x7F) | 0x80);
    for (const x of b) put(x);
}

const header = Buffer.alloc(14);
header.write('MThd', 0, 'latin1');
header.writeUInt32BE(6, 4);
header.writeUInt16BE(1, 8);
header.writeUInt16BE(tracks, 10);
header.writeUInt16BE(480, 12);
fs.writeSync(fd, header, 0, 14, 0);
position = 14;

let endTick = 0, total = 0;
for (let index = 0; index < tracks; ++index) {
    const tempoTrack = index === 0;
    flush();
    const lengthAt = position + 4;
    fs.writeSync(fd, Buffer.from('MTrk\0\0\0\0', 'latin1'), 0, 8, position);
    position += 8;
    const dataStart = position;
    let tick = 0, last = 0, running = 0;
    const open = new Map();
    function meta(at, bytes) { vlq(at - last); last = at; put(0xFF); put(bytes[0]); vlq(bytes.length - 1); for (let i = 1; i < bytes.length; ++i) put(bytes[i]); running = 0; ++total; }
    function sysex(at, bytes) { vlq(at - last); last = at; put(bytes[0]); vlq(bytes.length - 1); for (let i = 1; i < bytes.length; ++i) put(bytes[i]); running = 0; ++total; }
    function ch(at, bytes) { vlq(at - last); last = at; if (bytes[0] !== running) put(bytes[0]); for (let i = 1; i < bytes.length; ++i) put(bytes[i]); running = bytes[0]; ++total; }
    meta(0, [0x03, ...Buffer.from('Track ' + index, 'latin1')]);
    if (tempoTrack) meta(0, [0x51, 0x07, 0xA1, 0x20]);
    for (let i = 0; i < events; ++i) {
        tick += rand() < 0.3 ? 0 : ri(24);
        const c = (index * 3 + ri(3)) & 15;
        const r = rand();
        if (tempoTrack && r < 0.002) {
            const tempo = 300000 + ri(400000);
            meta(tick, [0x51, tempo >> 16, (tempo >> 8) & 255, tempo & 255]);
        }
        else if (r < 0.006) sysex(tick, [0xF0, 0x7E, 0x7F, 0xF7]);
        else if (r < 0.009) sysex(tick, [0xF0, 0x41, 0xF7]);
        else if (r < 0.010) sysex(tick, [0xF7, 0x91, 0x40]);
        else if (r < 0.015) ch(tick, [0x80 | c, 60 + ri(4), 30]);
        else if (r < 0.06) ch(tick, [0xB0 | c, ri(120), ri(128)]);
        else if (r < 0.07) ch(tick, [0xC0 | c, ri(128)]);
        else {
            const note = 58 + ri(8);
            const key = c * 128 + note;
            const sounding = open.get(key) || 0;
            if (sounding > 0 && rand() < 0.5) {
                ch(tick, rand() < 0.5 ? [0x80 | c, note, 64] : [0x90 | c, note, 0]);
                open.set(key, sounding - 1);
            }
            else {
                ch(tick, [0x90 | c, note, 1 + ri(127)]);
                open.set(key, sounding + 1);
            }
        }
    }
    tick += ri(48);
    meta(tick, [0x2F]);
    endTick = Math.max(endTick, tick);
    flush();
    const length = Buffer.alloc(4);
    length.writeUInt32BE(position - dataStart, 0);
    fs.writeSync(fd, length, 0, 4, lengthAt);
}
fs.closeSync(fd);
console.log('wrote ' + out + ' tracks=' + tracks + ' events=' + total + ' bytes=' + position + ' end-tick=' + endTick);

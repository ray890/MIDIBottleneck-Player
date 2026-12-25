// test generator (generated songs only, never the user's files).
// Writes a seeded random format-1 MIDI file and, with --cut T, the reference file the 32-bit partial load must equal:
// in every track the events before tick T; in a track that has any event at T or later (its end marker included),
// the notes still sounding at T ended at T (per channel and note: note-ons with velocity > 0 not yet ended by a
// note-off or a velocity-0 note-on, a note-off with none sounding counts nothing), in channel then note order as
// "8n kk 40", then the end marker at T. Other tracks are copied unchanged.
// Usage: node gen-cut-song.js <out.mid> [--seed S] [--tracks N] [--events E] [--big B] [--cut T --ref <ref.mid>]
//        [--damage]   (the last track's stated length 2 bytes too long, running past the file's end: the
//                      repairing reading loads it; applied to both files)
//        [--ticks]    print some event ticks of the big track (to choose cut ticks)
'use strict';
const fs = require('fs');

const args = process.argv.slice(2);
function opt(name, def) { const i = args.indexOf(name); return i >= 0 && i + 1 < args.length ? args[i + 1] : def; }
const out = args[0];
if (!out || out.startsWith('--')) { console.error('usage: node gen-cut-song.js <out.mid> [options]'); process.exit(2); }
const seed = Number(opt('--seed', '1')) >>> 0;
const tracks = Number(opt('--tracks', '6'));
const events = Number(opt('--events', '20000'));
const big = Number(opt('--big', '0'));            // events in one extra big track (0: none)
const cutArg = opt('--cut', null);
const refPath = opt('--ref', null);
const damage = args.includes('--damage');
if (cutArg !== null && !refPath) { console.error('--cut needs --ref'); process.exit(2); }

let state = seed || 1;
function rand() {   // mulberry32
    state = (state + 0x6D2B79F5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
function ri(n) { return Math.floor(rand() * n); }

// An event: { tick, kind: 'ch' | 'meta' | 'sysex', bytes: [...] } (channel: status and data; meta: type, data;
// sysex: status F0/F7 and the data after the length).
function makeTrack(index, count, tempoTrack) {
    const list = [];
    let tick = 0;
    const open = new Map();
    list.push({ tick: 0, kind: 'meta', bytes: [0x03, ...Buffer.from('Track ' + index, 'latin1')] });
    if (tempoTrack) list.push({ tick: 0, kind: 'meta', bytes: [0x51, 0x07, 0xA1, 0x20] });
    for (let i = 0; i < count; ++i) {
        tick += rand() < 0.3 ? 0 : ri(24);
        const ch = (index * 3 + ri(3)) & 15;
        const r = rand();
        if (tempoTrack && r < 0.002) {
            const tempo = 300000 + ri(400000);
            list.push({ tick, kind: 'meta', bytes: [0x51, tempo >> 16, (tempo >> 8) & 255, tempo & 255] });
        }
        else if (r < 0.006) list.push({ tick, kind: 'sysex', bytes: [0xF0, 0x7E, 0x7F, 0xF7] });   // long (4 with F0)
        else if (r < 0.009) list.push({ tick, kind: 'sysex', bytes: [0xF0, 0x41, 0xF7] });         // inline (3 with F0)
        else if (r < 0.010) list.push({ tick, kind: 'sysex', bytes: [0xF7, 0x91, 0x40] });         // escape, like a note
        else if (r < 0.015) list.push({ tick, kind: 'ch', bytes: [0x80 | ch, 60 + ri(4), 30] });   // a stray note-off
        else if (r < 0.06) list.push({ tick, kind: 'ch', bytes: [0xB0 | ch, ri(120), ri(128)] });
        else if (r < 0.07) list.push({ tick, kind: 'ch', bytes: [0xC0 | ch, ri(128)] });
        else {
            const note = 58 + ri(8);   // a small range: stacked notes happen
            const key = ch * 128 + note;
            const sounding = open.get(key) || 0;
            if (sounding > 0 && rand() < 0.5) {
                list.push({ tick, kind: 'ch', bytes: rand() < 0.5 ? [0x80 | ch, note, 64] : [0x90 | ch, note, 0] });
                open.set(key, sounding - 1);
            }
            else {
                list.push({ tick, kind: 'ch', bytes: [0x90 | ch, note, 1 + ri(127)] });
                open.set(key, sounding + 1);
            }
        }
    }
    tick += ri(48);
    list.push({ tick, kind: 'meta', bytes: [0x2F] });   // end marker (some notes left sounding)
    return list;
}

function vlq(v) {
    const b = [v & 0x7F];
    while ((v >>>= 7) > 0) b.unshift((v & 0x7F) | 0x80);
    return b;
}

function encodeTrack(list) {
    const bytes = [];
    let last = 0, running = 0;
    for (const e of list) {
        bytes.push(...vlq(e.tick - last));
        last = e.tick;
        if (e.kind === 'meta') { bytes.push(0xFF, e.bytes[0], ...vlq(e.bytes.length - 1), ...e.bytes.slice(1)); running = 0; }
        else if (e.kind === 'sysex') { bytes.push(e.bytes[0], ...vlq(e.bytes.length - 1), ...e.bytes.slice(1)); running = 0; }
        else {
            if (e.bytes[0] !== running) bytes.push(e.bytes[0]);
            bytes.push(...e.bytes.slice(1));
            running = e.bytes[0];
        }
    }
    return bytes;
}

function cutTrack(list, cut) {
    if (!list.some(e => e.tick >= cut)) return list;
    const kept = list.filter(e => e.tick < cut);
    const open = new Int32Array(16 * 128);
    for (const e of kept) {
        if (e.kind !== 'ch') continue;
        const s = e.bytes[0] & 0xF0, ch = e.bytes[0] & 15;
        if (s !== 0x80 && s !== 0x90) continue;
        const key = ch * 128 + e.bytes[1];
        if (s === 0x90 && e.bytes[2] > 0) ++open[key];
        else if (open[key] > 0) --open[key];
    }
    for (let ch = 0; ch < 16; ++ch)
        for (let note = 0; note < 128; ++note)
            for (let k = open[ch * 128 + note]; k > 0; --k) kept.push({ tick: cut, kind: 'ch', bytes: [0x80 | ch, note, 64] });
    kept.push({ tick: cut, kind: 'meta', bytes: [0x2F] });
    return kept;
}

function writeFile(path, lists) {
    const parts = [];
    const header = Buffer.alloc(14);
    header.write('MThd', 0, 'latin1');
    header.writeUInt32BE(6, 4);
    header.writeUInt16BE(1, 8);
    header.writeUInt16BE(lists.length, 10);
    header.writeUInt16BE(480, 12);
    parts.push(header);
    lists.forEach((list, t) => {
        const data = Buffer.from(encodeTrack(list));
        const h = Buffer.alloc(8);
        h.write('MTrk', 0, 'latin1');
        h.writeUInt32BE(data.length + (damage && t === lists.length - 1 ? 2 : 0), 4);
        parts.push(h, data);
    });
    fs.writeFileSync(path, Buffer.concat(parts));
}

const lists = [];
for (let t = 0; t < tracks; ++t) lists.push(makeTrack(t, events, t === 0));
if (big > 0) lists.splice(1, 0, makeTrack(tracks, big, false));
writeFile(out, lists);
let endTick = 0;
for (const list of lists) endTick = Math.max(endTick, list[list.length - 1].tick);
console.log('wrote ' + out + ' tracks=' + lists.length + ' end-tick=' + endTick);
if (args.includes('--ticks') && big > 0) {
    const b = lists[1];
    console.log('big-track ticks at 1/4, 1/2, 3/4: ' + [0.25, 0.5, 0.75].map(f => b[Math.floor(f * (b.length - 1))].tick).join(' '));
}
if (cutArg !== null) {
    const cut = Number(cutArg);
    writeFile(refPath, lists.map(list => cutTrack(list, cut)));
    console.log('wrote ' + refPath + ' cut=' + cut);
}

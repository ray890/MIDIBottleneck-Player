// ehcheck.js: looks through finished arm64 Android libraries and programs for the clang 18 fault described in README.md.
//   node v2/tools/andclang/ehcheck.js <file.so | program>...
// For every call with a clean-up address (exception tables), it takes each kept register (x19-x28, d8-d15) and stack place the
// clean-up reads, and reports a HIT when the way after the call sets it before using it and then joins the way after another call
// with the same clean-up address. That is what the fault leaves behind. Correct code can look like this too, so every hit is read by a person.
// Exit: 0 no hit, 1 hits, 2 could not check (missing file, not arm64, no exception tables, no disassembly).
'use strict';
const fs = require('fs'), path = require('path'), cp = require('child_process'), rl = require('readline');
const NDK = path.join(process.env.ANDROID_HOME || 'D:\\Android\\Sdk', 'ndk', '27.3.13750724', 'toolchains', 'llvm', 'prebuilt', 'windows-x86_64', 'bin');
const OBJDUMP = path.join(NDK, 'llvm-objdump.exe');
const READ = fs.readFileSync(path.join(__dirname, 'ehcheck-read.txt'), 'utf8').split(/\r?\n/).filter(l => l && l[0] !== '#').map(l => l.split(' | ')).map(([fn, set, why]) => ({ fn, set: new RegExp(set), why }));
const NORETURN = /<(_Unwind_Resume|__cxa_rethrow|__cxa_throw|__clang_call_terminate|__stack_chk_fail|_ZSt9terminatev|abort)(@plt)?>/;

function readElf(file) {   // the calls with a clean-up address, by function: Map start -> {end, sites: Map(call address -> pad)}
    const b = fs.readFileSync(file);
    if (b.length < 64 || b.readUInt32BE(0) !== 0x7f454c46) throw new Error('not an ELF file');
    if (b[4] !== 2 || b.readUInt16LE(18) !== 183) throw new Error('not arm64');
    const shoff = Number(b.readBigUInt64LE(40)), n = b.readUInt16LE(60), names = b.readUInt16LE(62), sec = [];
    for (let i = 0; i < n; i++) {
        const o = shoff + i * 64;
        sec.push({ name: b.readUInt32LE(o), addr: Number(b.readBigUInt64LE(o + 16)), off: Number(b.readBigUInt64LE(o + 24)), size: Number(b.readBigUInt64LE(o + 32)) });
    }
    const str = sec[names].off;
    for (const s of sec) { let e = str + s.name; while (b[e]) e++; s.name = b.toString('latin1', str + s.name, e); }
    const eh = sec.find(s => s.name === '.eh_frame'), lsda = sec.find(s => s.name === '.gcc_except_table');
    if (!eh || !lsda) throw new Error('no exception tables');
    let p = 0;
    const uleb = () => { let r = 0, m = 1, c; do { c = b[p++]; r += (c & 127) * m; m *= 128; } while (c & 128); return r; };
    const value = enc => {   // only what the NDK writes; anything else stops the check
        const at = eh.addr + p - eh.off; let v;
        if ((enc & 15) === 0x0b) { v = b.readInt32LE(p); p += 4; }
        else if ((enc & 15) === 0 || (enc & 15) === 0x0c || (enc & 15) === 4) { v = Number(b.readBigInt64LE(p)); p += 8; }
        else throw new Error('unknown pointer form ' + enc);
        return v && (enc & 0x70) === 0x10 ? v + at : v;
    };
    const cies = new Map(), out = new Map();
    for (let o = eh.off; o < eh.off + eh.size;) {
        const len = b.readUInt32LE(o); if (!len) { o += 4; continue; }
        const id = b.readUInt32LE(o + 4);
        if (id === 0) {
            p = o + 9; let aug = ''; while (b[p]) aug += String.fromCharCode(b[p++]); p++;
            uleb(); uleb(); uleb();
            const c = { fde: 0, lsda: 255, z: aug[0] === 'z' };
            if (c.z) { uleb(); for (const a of aug.slice(1)) { if (a === 'R') c.fde = b[p++]; else if (a === 'L') c.lsda = b[p++]; else if (a === 'P') { const e = b[p++]; value(e & 0x7f); } } }
            cies.set(o, c);
        } else {
            const c = cies.get(o + 4 - id); if (!c) throw new Error('exception table without its header');
            p = o + 8; const start = value(c.fde), size = value(c.fde & 15);
            if (c.z) uleb();
            const l = c.lsda === 255 ? 0 : value(c.lsda);
            if (l) {
                if (l < lsda.addr || l >= lsda.addr + lsda.size) throw new Error('clean-up table outside its section');
                p = l - lsda.addr + lsda.off;
                if (b[p++] !== 255) throw new Error('unknown clean-up table form');
                if (b[p++] !== 255) uleb();
                if (b[p++] !== 1) throw new Error('unknown call table form');
                const end = uleb() + p, ranges = [];
                while (p < end) { const s = uleb(), z = uleb(), pad = uleb(); uleb(); if (pad) ranges.push([start + s, start + s + z, start + pad]); }
                if (ranges.length) out.set(start, { end: start + size, ranges });
            }
        }
        o += 4 + len;
    }
    return out;
}

const reg = r => /^[wx]\d+$/.test(r) ? 'x' + r.slice(1) : /^[bhsdqv]\d+$/.test(r) ? 'v' + r.slice(1) : null;
const kept = r => { const n = +r.slice(1); return r[0] === 'x' ? n >= 19 && n <= 28 : r[0] === 'v' ? n >= 8 && n <= 15 : true; };
function decode(op, args) {   // what one instruction sets and reads (kept registers and [sp,#n] places)
    const def = new Set(), use = new Set(), a = args.split('//')[0], add = (s, r) => { if (r && kept(r)) s.add(r); };
    const mem = a.indexOf('['), front = (mem < 0 ? a : a.slice(0, mem)).split(',').map(s => s.trim()).filter(Boolean);
    const regs = front.map(s => reg(s.replace(/[.{ ].*$/, '').replace(/^\{\s*/, '')));
    if (mem >= 0) for (const m of a.slice(mem).matchAll(/\b[wx]\d+\b/g)) add(use, reg(m[0]));
    const store = /^(st|prfm)/.test(op), sp = a.match(/\[sp(?:, #(0x[0-9a-f]+|\d+))?\]$/);
    const none = store || /^(cmp|cmn|tst|ccmp|ccmn|fcmp|fccmp|b|b\..*|bl|blr|br|ret|cbn?z|tbn?z|msr|nop|dmb|brk|hint)$/.test(op);
    const defs = none ? 0 : /^ld(n?p|psw|xp|axp)/.test(op) ? 2 : 1;
    regs.forEach((r, i) => { if (i < defs) { add(def, r); if (/^(movk|bfi|bfxil|bfm|ins|mla|mls|fmla|fmls|bif|bit|bsl)$/.test(op) || /\[/.test(front[i])) add(use, r); } else add(use, r); });
    if (sp) {
        const off = +(sp[1] || 0), wide = /^[qv]/.test(front[0] || '') ? 16 : 8, c = /^(ld|st)n?p/.test(op) ? 2 : 1;
        for (let i = 0; i < c; i++) (store ? def : use).add('s' + (off + i * wide));
    }
    return { def, use };
}

// The set value is the call's own result (the only source register is x0 or x1, not yet overwritten): never the fault, whose value is there before the call.
function own(i, fresh) { const m = i.args.match(/^(?:[wx](?:19|2\d), )?[wx]([01])\b/); return /^(str|mov)$/.test(i.op) && !!m && fresh.has(m[1]); }

function check(fn, code) {   // code: Map address -> {op, args, text}
    const site = new Map(), cache = new Map(), hits = [];
    let calls = 0;
    for (const [a, i] of code) if (i.op === 'bl' || i.op === 'blr') { const r = fn.ranges.find(r => a >= r[0] && a < r[1]); if (r) { site.set(a, r[2]); calls++; } }
    const target = i => { const m = i.args.match(/(?:^|, )0x([0-9a-f]+)/g); return m ? parseInt(m[m.length - 1].replace(/^, /, ''), 16) : NaN; };
    const read = (pad, r) => {   // does the clean-up read r before setting it?
        const key = pad + r; if (cache.has(key)) return cache.get(key);
        const seen = new Set(), todo = [pad]; let live = false;
        while (todo.length && !live) {
            const a = todo.pop(), i = code.get(a); if (!i || seen.has(a)) continue; seen.add(a);
            if (i.use.has(r)) { live = true; break; }
            if (i.def.has(r) || i.op === 'ret' || i.op === 'br' || (i.op === 'bl' && NORETURN.test(i.args))) continue;
            if (i.op === 'b') { todo.push(target(i)); continue; }
            if (/^(b\.|cb|tb)/.test(i.op)) todo.push(target(i));
            todo.push(a + 4);
        }
        cache.set(key, live); return live;
    };
    const after = a => {   // the straight way after a call, to the next branch or call
        const way = []; let at = a + 4;
        for (let k = 0; k < 60; k++) { const i = code.get(at); if (!i) break; way.push(at); if (i.op === 'b') { at = target(i); continue; } if (/^(b\.|cb|tb|bl|ret|br)/.test(i.op)) break; at += 4; }
        return way;
    };
    const byPad = new Map(); for (const [a, p] of site) { if (!byPad.has(p)) byPad.set(p, []); byPad.get(p).push(a); }
    for (const [pad, list] of byPad) {
        if (list.length < 2) continue;
        const ways = list.map(a => [a, after(a)]);
        for (const [a, way] of ways) for (const [b, other] of ways) {
            if (a === b) continue;
            const set = new Set(other), join = way.findIndex(x => set.has(x)); if (join <= 0) continue;
            const used = new Set(), done = new Set(), fresh = new Set(['0', '1']);   // fresh: x0 and x1 while they hold the call's own result
            for (const x of way.slice(0, join)) {
                const i = code.get(x); i.use.forEach(r => used.add(r)); for (const r of i.def) if (!used.has(r) && !done.has(r)) { done.add(r); if (!own(i, fresh) && read(pad, r)) hits.push({ call: a, other: b, pad, reg: r, at: x, text: i.op + ' ' + i.args }); }
                if (!/^(st|cmp|tst)/.test(i.op)) { const m = i.args.match(/^[wx]([01])\b/); if (m) fresh.delete(m[1]); }
            }
        }
    }
    const once = new Map(); for (const h of hits) once.set(h.call + h.reg, h);
    return { calls, hits: [...once.values()] };
}

async function run(file) {
    const fns = readElf(file); let calls = 0, count = 0, known = 0, seen = 0, cur = null, name = '', label = '', code = new Map();
    const end = () => { if (!cur) return; seen++; const r = check(cur, code); calls += r.calls; for (const h of r.hits) { const ok = READ.find(k => name.includes(k.fn) && k.set.test(h.text)); if (ok) known++; else count++; console.log(`${ok ? 'READ, CORRECT (' + ok.why + ')' : 'HIT'} ${path.basename(file)} ${name}\n    call ${h.call.toString(16)}: ${h.reg} is set after it (${h.at.toString(16)}: ${h.text}); clean-up ${h.pad.toString(16)} reads it; shared with call ${h.other.toString(16)}`); } cur = null; code = new Map(); };
    const p = cp.spawn(OBJDUMP, ['-d', '--no-show-raw-insn', file], { stdio: ['ignore', 'pipe', 'pipe'] });
    let err = ''; p.stderr.on('data', d => err += d); const closed = new Promise((ok, bad) => { p.on('error', bad); p.on('close', ok); });
    for await (const l of rl.createInterface({ input: p.stdout })) {
        let m = l.match(/^([0-9a-f]+) <(.*)>:$/); if (m) { label = m[2]; continue; }
        m = l.match(/^\s*([0-9a-f]+):\s+(\S+)\s*(.*)$/); if (!m) continue;
        const a = parseInt(m[1], 16); if (cur && a >= cur.end) end();
        if (!cur && fns.has(a)) { cur = fns.get(a); name = label; }
        if (cur) code.set(a, Object.assign({ op: m[2], args: m[3] }, decode(m[2], m[3])));
    }
    end();
    if (await closed) throw new Error('the disassembler failed: ' + err.slice(0, 200));
    if (seen !== fns.size || !calls) throw new Error(`only ${seen} of ${fns.size} functions were found in the disassembly`);
    console.log(`${count ? 'HITS ' + count : 'CLEAN'} ${file}: ${seen} functions, ${calls} calls with a clean-up${known ? `, ${known} place(s) read before and correct` : ''}`);
    return count;
}
(async () => {
    const files = process.argv.slice(2); let rc = files.length ? 0 : 2;
    if (!files.length) console.log('ERROR no file given');
    for (const f of files) try { if (await run(f) && rc < 2) rc = 1; } catch (e) { console.log(`ERROR ${f}: ${e.message}`); rc = 2; }
    process.exitCode = rc;
})();

// Profiles the Android player for every output: per-thread processor time, the Live tab's figures and a simpleperf profile.
//   node profile.js <serial> <song path on the phone> <output folder> [--outputs=a|b|c] [--seek=0..1] [--play=18]
//        [--profile=22] [--pkg=<player package>] [--uri=<content uri of the song>] [--libs=<folder of the unstripped libraries>]
// --uri opens the song as a files app does, with a read grant for that one song (for a build without file access).
// Needs debug builds of our apps (run-as). The player's and the Synth app's settings are saved first and put back at the end.
// Exit code: 0 all runs done, 1 some run NOT RUN, 2 ERROR (nothing measured). Prints one line per run; see README.md.
const { execFileSync } = require('child_process');
const fs = require('fs');
const path = require('path');

const ADB = process.env.MBPROF_ADB || 'D:/Android/Sdk/platform-tools/adb.exe';
const NDK = 'D:/Android/Sdk/ndk/27.3.13750724';
const SP_DEVICE = NDK + '/simpleperf/bin/android/arm64/simpleperf';
const SP_PC = NDK + '/simpleperf/bin/windows/x86_64/simpleperf.exe';
let LIBS = path.resolve(__dirname, '../../../android/core/build/intermediates/library_jni'); // unstripped libraries of the last build
const SYNTH_PKG = 'org.midibottleneck.bassynth';
const TMP = '/data/local/tmp';
const DEFAULT_OUTPUTS = ['None', 'MS-1', 'Sonivox (Built-in)', 'Built-in synth (FM)', 'MIDIBottleneck Synth'];

class Fail extends Error {}
const sleep = ms => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
const stamp = () => new Date().toLocaleTimeString('en-US');

// ---- arguments ----
const opts = {}; const pos = [];
for (const a of process.argv.slice(2)) { const m = a.match(/^--(\w+)=(.*)$/); if (m) opts[m[1]] = m[2]; else pos.push(a); }
if (pos.length !== 3) { console.log('ERROR usage: node profile.js <serial> <song path on the phone> <output folder> [--outputs=a|b] [--seek=0..1]'); process.exit(2); }
const [serial, song, outDir] = pos;
if (opts.libs) LIBS = path.resolve(opts.libs);
const outputs = opts.outputs ? opts.outputs.split('|') : DEFAULT_OUTPUTS;
const seek = Number(opts.seek || 0), playS = Number(opts.play || 18), profS = Number(opts.profile || 22);

// ---- adb ----
const adb = (args, o = {}) => execFileSync(ADB, ['-s', serial, ...args], { timeout: 90000, maxBuffer: 1 << 27, stdio: ['pipe', 'pipe', 'pipe'], ...o });
const sh = cmd => adb(['shell', cmd], { encoding: 'utf8' }).replace(/\r/g, '');

// ---- screen reading ----
function screen() {
  for (let i = 0; i < 20; i++) { // the dump fails while the app is busy starting or loading
    sh('rm -f /sdcard/mbprof.xml; uiautomator dump /sdcard/mbprof.xml >/dev/null 2>&1; true');
    const xml = sh('cat /sdcard/mbprof.xml 2>/dev/null; true');
    if (xml.includes('<node')) {
      const nodes = [];
      for (const m of xml.matchAll(/<node [^>]*>/g)) {
        const g = k => (m[0].match(new RegExp(' ' + k + '="([^"]*)"')) || [])[1] || '';
        const b = g('bounds').match(/\d+/g).map(Number);
        nodes.push({ text: g('text').replace(/&#10;/g, ' '), desc: g('content-desc'), cls: g('class'), x: (b[0] + b[2]) >> 1, y: (b[1] + b[3]) >> 1, b });
      }
      return { xml, nodes };
    }
    sleep(2000);
  }
  throw new Fail('the screen could not be read (uiautomator)');
}
const find = (s, re) => s.nodes.find(n => re.test(n.text));
function front(pkg) {
  const r = sh('dumpsys activity activities | grep -m1 ResumedActivity; true');
  if (!r.includes(pkg + '/')) throw new Fail('the player is not in front (' + r.trim().slice(0, 120) + ')');
}
function tap(pkg, x, y) { front(pkg); sh(`input tap ${x} ${y}`); sleep(900); }
function tapText(pkg, re, what) { const n = find(screen(), re); if (!n) throw new Fail('not on screen: ' + what); tap(pkg, n.x, n.y); return n; }

// ---- settings files (debug build: run-as) ----
const readFile = (pkg, f) => adb(['exec-out', `run-as ${pkg} cat ${f}`]);
function writeFile(pkg, f, buf) { // "shell" with stdin: "exec-in" wrote nothing on the G6
  adb(['shell', `run-as ${pkg} sh -c 'cat > ${f}'`], { input: buf });
  if (!readFile(pkg, f).equals(buf)) throw new Fail('could not write ' + pkg + ' ' + f);
}
function saveSettings(pkg) {
  const list = sh(`run-as ${pkg} ls shared_prefs 2>&1; true`);
  if (/not debuggable|unknown package|run-as:/.test(list)) throw new Fail(pkg + ' is not a debug build: ' + list.trim());
  if (/No such file/.test(list)) return [];
  return list.split(/\s+/).filter(Boolean).map(n => ({ pkg, f: 'shared_prefs/' + n, data: readFile(pkg, 'shared_prefs/' + n) }));
}
function restoreSettings(saved) {
  let ok = true;
  for (const p of new Set(saved.map(s => s.pkg))) sh('am force-stop ' + p);
  for (const s of saved) {
    try { writeFile(s.pkg, s.f, s.data); }
    catch (e) { ok = false; console.log('WARNING settings file not put back: ' + s.pkg + ' ' + s.f); }
  }
  return ok;
}
// ---- choose the output on the Setup tab (names as the list shows them) ----
function chooseOutput(pkg, output) {
  const value = () => { const s = screen(); const label = find(s, /^Output:$/); if (!label) throw new Fail('no "Output:" on screen'); return s.nodes.find(n => n !== label && Math.abs(n.y - label.y) < 40 && n.text); };
  let v = value();
  if (v.text === output) return;
  tap(pkg, v.x, v.y);
  const entry = screen().nodes.find(n => n.text === output);
  if (!entry) { sh('input keyevent 4'); sleep(800); throw new Fail('output not offered by this phone'); }
  tap(pkg, entry.x, entry.y); sleep(2000);
  v = value();
  if (v.text !== output) throw new Fail('the output did not change (the player shows "' + v.text + '")');
}

// ---- Sonivox: "When full" = Drop oldest events: it is the default, so a run removes a stored other choice ----
const dropOldestPrefs = buf => Buffer.from(buf.toString('utf8').replace(/\s*<int name="synth\.evbufFull" value="-?\d+" \/>/, '').replace(/\s*<string name="synth\.evbufFull">[^<]*<\/string>/, ''));

// ---- thread sampler (runs on the phone) ----
const SAMPLER = `# sh mbprof_thr.sh SECONDS OUT PID...   : every 0.5 s: "T uptime", then stat (and schedstat where the kernel has it) of every thread
END=$(($(date +%s) + $1)); OUT=$2; shift 2; : > $OUT
while [ $(date +%s) -lt $END ]; do
  echo "T $(cut -d' ' -f1 /proc/uptime)" >> $OUT
  for p in "$@"; do grep . /proc/$p/task/*/stat /proc/$p/task/*/schedstat 2>/dev/null >> $OUT; done
  sleep 0.5
done
`;
function threadTimes(text, pidNames) {
  const th = new Map(); let first = 0, last = 0;
  for (const line of text.split('\n')) {
    let m;
    if ((m = line.match(/^T ([\d.]+)/))) { last = Number(m[1]); if (!first) first = last; continue; }
    if (!(m = line.match(/^\/proc\/(\d+)\/task\/(\d+)\/(stat|schedstat):(.*)$/))) continue;
    const key = m[1] + '/' + m[2];
    const t = th.get(key) || { app: pidNames[m[1]], tid: m[2], name: '' };
    if (m[3] === 'stat') {
      const s = m[4].match(/^\d+ \((.*)\) (.*)$/); if (!s) continue;
      const f = s[2].split(' '); t.name = s[1];
      const ticks = Number(f[11]) + Number(f[12]); // utime + stime, 10 ms each
      if (t.t0 === undefined) t.t0 = ticks; t.t1 = ticks;
    } else {
      const f = m[4].split(' ').map(Number);
      if (t.r0 === undefined) { t.r0 = f[0]; t.w0 = f[1]; } t.r1 = f[0]; t.w1 = f[1];
    }
    th.set(key, t);
  }
  const rows = [...th.values()].map(t => ({
    app: t.app, name: t.name, tid: t.tid,
    cpu: t.r1 !== undefined ? (t.r1 - t.r0) / 1e9 : (t.t1 - t.t0) / 100,
    wait: t.r1 !== undefined ? (t.w1 - t.w0) / 1e9 : null,
  })).sort((a, b) => b.cpu - a.cpu);
  return { rows, seconds: last - first, fine: rows.some(r => r.wait !== null) };
}

// ---- Live tab figures ----
const LIVE = [['timeline', 'TIMELINE / OUTPUT'], ['lag', 'LAG CURRENT / MAXIMUM'], ['maxRate', 'MAXIMUM RATE'], ['queue', 'QUEUE NOW / MAXIMUM'], ['sent', 'EVENTS SENT / DROPPED']];
function liveFigures(s) {
  const out = {};
  for (const [k, label] of LIVE) {
    const i = s.nodes.findIndex(n => n.text.toUpperCase() === label);
    out[k] = i >= 0 && s.nodes[i + 1] ? s.nodes[i + 1].text : null;
  }
  return out;
}

// ---- profile report on the PC ----
function report(data, rows, pkg) {
  const sp = args => execFileSync(SP_PC, ['report', '-i', data, ...args], { encoding: 'utf8', timeout: 120000, maxBuffer: 1 << 26, stdio: ['pipe', 'pipe', 'pipe'] });
  const dsos = sp(['--sort', 'dso']);
  const total = Number((dsos.match(/^Samples: (\d+)/m) || [])[1] || 0);
  if (!total) throw new Fail('the profile has no samples');
  // simpleperf looks for symbols at <symfs>/<path on the phone>: put the unstripped library there
  const symfs = path.join(outDir, 'symfs');
  const flavour = pkg.endsWith('.android6') ? 'android6Debug' : 'modernDebug';
  const lib = path.join(LIBS, flavour, 'copy' + flavour[0].toUpperCase() + flavour.slice(1) + 'JniLibsProjectOnly/jni/arm64-v8a/libmidibn_android.so');
  for (const m of dsos.matchAll(/(\/data\/\S*libmidibn_android\.so)/g)) {
    if (!fs.existsSync(lib)) break;
    fs.mkdirSync(path.join(symfs, path.posix.dirname(m[1])), { recursive: true });
    fs.copyFileSync(lib, path.join(symfs, m[1]));
  }
  const sym = fs.existsSync(symfs) ? ['--symfs', symfs] : [];
  const names = [...new Set(rows.filter(r => r.app === pkg && r.cpu >= 0.1).map(r => r.name))].slice(0, 6);
  let out = '== sampled processor time by thread\n' + sp([...sym, '--sort', 'comm']).split('\n').slice(0, 24).join('\n') + '\n';
  for (const n of names.map(x => pkg.endsWith(x) ? pkg : x)) out += // simpleperf knows the main thread by the whole package name
     `\n== thread "${n}": largest functions (share of this thread)\n` + sp([...sym, '--comms', n, '--sort', 'dso,symbol']).split('\n').slice(1, 24).map(l => l.replace(/\/data\/app\/\S*?\/(?=lib\w*\.so)/, '').slice(0, 200)).join('\n') + '\n';
  return out;
}

// ---- one output ----
function run(pkg, output, savedPrefs, tag) {
  const synth = output === 'MIDIBottleneck Synth';
  sh('am force-stop ' + pkg);
  writeFile(pkg, 'shared_prefs/midibn_player.xml', /^Sonivox/.test(output) ? dropOldestPrefs(savedPrefs) : savedPrefs); // every run starts from the same settings
  sh('input keyevent 224'); // wake only (never the power key)
  sh(`am start -a android.intent.action.VIEW ${opts.uri ? `--grant-read-uri-permission -d '${opts.uri}'` : `-d 'file://${encodeURI(song)}'`} -t audio/midi -n ${pkg}/org.midibottleneck.player.MainActivity`);
  const base = path.posix.basename(song);
  let s;
  for (let i = 0; ; i++) {
    sleep(3000); s = screen();
    if (find(s, new RegExp('^' + base.replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '$'))) break;
    if (find(s, /^Unable to open/)) throw new Fail('the player could not open the song');
    if (i >= 40) throw new Fail('the song did not finish loading');
  }
  front(pkg);
  chooseOutput(pkg, output);
  s = screen();
  const model = find(s, /^Rate model:$/);
  const modelName = model && (s.nodes.find(n => n !== model && Math.abs(n.y - model.y) < 40 && n.text) || {}).text;
  const whenFull = /^Sonivox/.test(output) ? 'Drop oldest events (the default)' : '';
  tapText(pkg, /^LIVE$/i, 'the Live tab');
  s = screen();
  // the bar at the bottom: position, seek bar, length (the Live tab's own figure reads 0 / 0 until the first play)
  const seekBar = sc => {
    const bar = sc.nodes.find(n => /SeekBar/.test(n.cls) && n.b[1] > sc.nodes[0].b[3] * 0.75);
    if (!bar) throw new Fail('no seek bar');
    const times = sc.nodes.filter(n => /^\d+(:\d\d)+\.\d+$/.test(n.text) && Math.abs(n.y - bar.y) < 80).sort((a, b) => a.x - b.x);
    if (times.length !== 2) throw new Fail('the position and length beside the seek bar were not found');
    const [from, length] = times.map(n => n.text.split(':').reduce((a, x) => a * 60 + Number(x), 0));
    return { bar, from, length };
  };
  if (seek > 0) {
    const { bar } = seekBar(s);
    tap(pkg, Math.round(bar.b[0] + seek * (bar.b[2] - bar.b[0])), bar.y);
    s = screen();
  }
  const { from, length } = seekBar(s); // where this play starts, and how long it can last before the song ends by itself
  if (seek > 0 && Math.abs(from - seek * length) > 0.1 * length) throw new Fail('the seek did not land (at ' + from.toFixed(1) + ' s of ' + length.toFixed(1) + ' s)');
  const endsItself = length - from < playS + 2; // then a second tap would start the song again
  const reset = find(s, /^Reset statistics$/);
  if (reset) { tap(pkg, reset.x, reset.y); s = screen(); }
  const play = find(s, /^(Play|Resume)$/);
  if (!play) throw new Fail('no Play button');

  const pid = sh(`pidof ${pkg}; true`).trim();
  if (!pid) throw new Fail('the player is not running');
  const pidNames = { [pid]: pkg }; const pids = [pid];
  if (synth) { const p = sh(`pidof ${SYNTH_PKG}; true`).trim(); if (!p) throw new Fail('the Synth app is not running'); pidNames[p] = SYNTH_PKG; pids.push(p); }
  const apps = synth ? [['player', pkg], ['synthapp', SYNTH_PKG]] : [['player', pkg]];
  sh(`rm -f ${TMP}/mbprof_*.data ${TMP}/mbprof_*.log ${TMP}/mbprof_thr.txt; logcat -c; true`);
  // "cd ...;" not "&&", and </dev/null: otherwise "adb shell" waits for the job to end, so it all ran before Play (found on the G6)
  const t = Date.now();
  sh(`cd ${TMP}; nohup sh mbprof_thr.sh ${profS + 3} ${TMP}/mbprof_thr.txt ${pids.join(' ')} </dev/null >/dev/null 2>&1 &`);
  for (const [n, a] of apps) sh(`cd ${TMP}; nohup ./mbprof_simpleperf record --app ${a} -e cpu-clock -f 1000 --duration ${profS} -o ${TMP}/mbprof_${n}.data </dev/null >${TMP}/mbprof_${n}.log 2>&1 &`);
  if (Date.now() - t > 8000) throw new Fail('starting the recorders took ' + Math.round((Date.now() - t) / 1000) + ' s: they ran before Play');
  sleep(1500);
  const t0 = Date.now();
  front(pkg); sh(`input tap ${play.x} ${play.y}`);
  sleep(playS * 1000);
  if (!endsItself) { front(pkg); sh(`input tap ${play.x} ${play.y}`); } // the same button now pauses
  const played = endsItself ? length - from : (Date.now() - t0) / 1000;
  sleep(Math.max(0, (profS + 6) * 1000 - (Date.now() - t0)));
  s = screen();
  fs.writeFileSync(path.join(outDir, tag + '_live.xml'), s.xml);
  const live = liveFigures(s);
  if (!live.lag) throw new Fail('the Live tab figures were not found');
  if (/^0(\D|$)/.test(live.sent || '0')) throw new Fail('no events were sent: the song did not play');
  fs.writeFileSync(path.join(outDir, tag + '_logcat.txt'), adb(['exec-out', 'logcat -d -v time']));
  const thr = sh(`cat ${TMP}/mbprof_thr.txt`);
  fs.writeFileSync(path.join(outDir, tag + '_thr.txt'), thr);
  const times = threadTimes(thr, pidNames);
  if (!times.rows.some(r => r.cpu > 0.2)) throw new Fail('no thread used processor time in the sampled window: it did not cover the play');
  let reports = '', profNote = '';
  for (const [n] of apps) {
    const local = path.join(outDir, `${tag}_${n}.perf.data`);
    try {
      adb(['pull', `${TMP}/mbprof_${n}.data`, local]);
      reports += `######## ${n}\n` + report(local, times.rows, n === 'player' ? pkg : SYNTH_PKG);
    } catch (e) {
      profNote += ` | no profile of ${n}: ` + String(e.message).split('\n')[0].slice(0, 200) + ' / on the phone: ' + sh(`tail -2 ${TMP}/mbprof_${n}.log; true`).replace(/\s+/g, ' ').slice(-160);
    }
  }
  fs.writeFileSync(path.join(outDir, tag + '_report.txt'), reports);
  return { output, live, times, modelName, whenFull, played, from, length, endsItself, profNote };
}

// ---- main ----
function main() {
  fs.mkdirSync(outDir, { recursive: true });
  let state = '';
  try { state = adb(['get-state'], { encoding: 'utf8' }).trim(); } catch { }
  if (state !== 'device') throw new Fail('no phone with serial ' + serial);
  const installed = sh('pm list packages org.midibottleneck').split('\n').map(l => l.replace('package:', ''));
  const pkg = opts.pkg || ['org.midibottleneck.player', 'org.midibottleneck.player.android6'].find(p => installed.includes(p));
  if (!pkg || !installed.includes(pkg)) throw new Fail('the player is not installed');
  if (!sh(`ls '${song}' 2>/dev/null; true`).trim()) throw new Fail('no song on the phone at ' + song);
  const saved = saveSettings(pkg).concat(installed.includes(SYNTH_PKG) ? saveSettings(SYNTH_PKG) : []);
  const prefs = (saved.find(s => s.pkg === pkg && s.f === 'shared_prefs/midibn_player.xml') || {}).data;
  if (!prefs) throw new Fail('the player has no settings file yet: start it once first');
  const backup = path.join(outDir, 'saved'); fs.mkdirSync(backup, { recursive: true });
  for (const s of saved) fs.writeFileSync(path.join(backup, s.pkg + '__' + path.posix.basename(s.f)), s.data);
  adb(['push', SP_DEVICE, TMP + '/mbprof_simpleperf']);
  writeSampler();
  sh(`chmod 755 ${TMP}/mbprof_simpleperf`);
  const lines = [`Profile of ${pkg} on ${sh('getprop ro.product.model').trim()} (Android ${sh('getprop ro.build.version.release').trim()}), song ${path.posix.basename(song)}, ${new Date().toDateString()} ${stamp()}`];
  let notRun = 0;
  try {
    outputs.forEach((output, i) => {
      const tag = `${i + 1}_${output.replace(/[^A-Za-z0-9-]+/g, '_').replace(/_+$/, '')}`;
      let line;
      try {
        const r = run(pkg, output, prefs, tag);
        const top = r.times.rows.filter(x => x.cpu >= 0.05).slice(0, 8);
        line = `${output} | lag now/max ${r.live.lag} | highest rate ${r.live.maxRate} | waiting now/most ${r.live.queue} | sent/dropped ${r.live.sent} | rate model ${r.modelName} | ${r.whenFull ? 'When full ' + r.whenFull + ' | ' : ''}played ${r.played.toFixed(1)} s from ${r.from.toFixed(1)} s of ${r.length.toFixed(1)} s${r.endsItself ? ' (the song ended by itself)' : ''}${r.profNote}`;
        line += `\n    processor time by thread over ${r.times.seconds.toFixed(0)} s${r.times.fine ? ' (with time spent waiting for a core)' : ' (10 ms ticks; this kernel does not count waiting for a core)'}: ` +
          top.map(x => `${x.app === pkg ? '' : 'Synth app '}${x.name} ${x.cpu.toFixed(2)} s${x.wait !== null ? ' +' + x.wait.toFixed(2) + ' s waiting' : ''}`).join(', ');
      } catch (e) {
        notRun++;
        line = `${output} | NOT RUN: ${e instanceof Fail ? e.message : 'script or adb error: ' + String(e.message).slice(0, 300)}`;
      }
      lines.push(line); console.log(stamp() + ' ' + line);
      fs.writeFileSync(path.join(outDir, 'summary.txt'), lines.join('\n') + '\n');
    });
  } finally {
    const ok = restoreSettings(saved);
    sh(`rm -f ${TMP}/mbprof_* /sdcard/mbprof.xml`);
    sh('input keyevent 224');
    sh(`am start -n ${pkg}/org.midibottleneck.player.MainActivity`);
    const msg = ok ? 'Settings put back and read back identical.' : 'WARNING: a settings file differs; the saved copies are in ' + backup;
    lines.push(msg); console.log(msg);
    fs.writeFileSync(path.join(outDir, 'summary.txt'), lines.join('\n') + '\n');
  }
  process.exit(notRun ? 1 : 0);
}
function writeSampler() {
  const local = path.join(outDir, 'mbprof_thr.sh');
  fs.writeFileSync(local, SAMPLER);
  adb(['push', local, TMP + '/mbprof_thr.sh']);
}

try { main(); } catch (e) { console.log('ERROR ' + (e instanceof Fail ? e.message : e.stack)); process.exit(2); }

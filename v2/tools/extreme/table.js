// usage: node table.js RESULT.txt ... : one line per run of midibn-real-play, with the sound thread's time sorted into kinds of work
'use strict';
const fs = require('fs'); const files = process.argv.slice(2);
if (!files.length) { console.log('RESULT: ERROR usage: node table.js RESULT.txt ...'); process.exit(2); }
const kinds = [   // the first that fits
  ['sound', /WT_ProcessVoice|WT_UpdateVoice|WT_Voice|WT_Interp|WT_Noise|EAS_Calculate2toX|VMAddSamples|MIDIBN_(Limit|Finish)|EAS_MixEngine|EAS_MixStream|EAS_PEProcess|loop_|kernel|voice_render|hyb_env|vp_units|fm_log2|mod_input|limiter|fx_|chorus|reverb|delay|mixer|WT_VoiceFilter|^memset$|dc_block|level|output/i],
  ['choosing a voice', /MIDIBNChoose|MIDIBNScore|VMCheckPoly|VMSteal|vp_steal|vp_pend|vp_victim|vp_nosteal|vp_find|vp_mark|vp_v_level|vp_nf/i],
  ['starting and ending notes', /^VM|^WT_|^DLS_|vpool_|^vp_|hyb_|gm_|fmsynth_note/],
  ['handling messages', /./]];
for (const f of files) {
  let t; try { t = fs.readFileSync(f, 'utf8'); } catch (e) { console.log(f + ': NOT RUN (no file)'); continue; }
  if (!/RESULT: MEASURED/.test(t)) { console.log(f + ': NOT RUN'); continue; }
  const g = (re, k = 1) => { const m = re.exec(t); return m ? +m[k] : NaN; };
  const starts = g(/asked for (\d+)/), msgs = g(/, (\d+) messages; the engine/), drop = g(/messages dropped (\d+)/), refused = g(/starts refused (\d+)/), stolen = g(/sounding voice (\d+)/), reach = g(/reached the synth (?:about \(half its messages\) )?(\d+)/);
  const th = t.split(/^thread /m).slice(1).map(x => { const busy = +/busy ([\d.]+)/.exec(x)[1], s = {}; let sum = 0;
    for (const m of x.matchAll(/^ +([\d.]+) %  (.+)$/gm)) { const k = kinds.find(q => q[1].test(m[2]) )[0]; s[k] = (s[k] || 0) + +m[1]; sum += +m[1]; }
    return { busy, s, sum, sound: /WT_ProcessVoice|loop_fb|loop_mod/.test(x), send: /EngineCore/.test(x) }; });
  const snd = th.find(x => x.sound) || { busy: 0, s: {}, sum: 1 }, snr = th.find(x => x.send && x !== snd) || { busy: 0 };
  const part = kinds.map(k => k[0] + ' ' + ((snd.s[k[0]] || 0) / snd.sum * snd.busy).toFixed(1)).join(', ');
  console.log(`${f.replace(/^.*[\\/]|\.txt$/g, '')}: starts ${starts}, messages lost ${(100 * drop / msgs).toFixed(1)} %, starts reaching ${(100 * reach / starts).toFixed(1)} %, refused ${(100 * refused / starts).toFixed(1)} %, took a voice ${(100 * stolen / starts).toFixed(1)} %; limit lowered ${g(/lowered (\d+)/)} (lowest ${g(/lowest (\d+)/)}); sender late ${g(/behind at most (\d+)/)} ms, synth late ${g(/synth late at most (\d+)/)} ms, voices ${g(/sounding (\d+) on/)}, gaps ${g(/missing sound (\d+)/)} ms in ${g(/ms in (\d+) gaps/)}; sound thread ${snd.busy} % (${part}); sender ${snr.busy} %${/merged.*\((.*)\), (.*) ns/.test(t) ? '; merged: ' + RegExp.$1 + ' left, ' + RegExp.$2 + ' ns' : ''}`);
}

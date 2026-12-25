package org.midibottleneck.player;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.AudioTimestamp;
import android.media.MediaRecorder;
import android.media.midi.MidiReceiver;
import android.util.Log;

import java.util.Arrays;
import java.util.Locale;

/**
 * debug builds only (disabled by default, see src/debug/AndroidManifest.xml). A measurement without a person:
 *
 *   adb shell am broadcast -n <package>/org.midibottleneck.player.LatencyProbeReceiver --ei count 20 --ez record true
 *
 * Sends `count` note-ons (middle C, velocity 127, one every `gap` ms, each released after 150 ms) through the virtual device of
 * {@link LatencyProbeService}. The player must have MIDI In on with "Latency probe" ticked and the output on the built-in synth.
 * With record=true the microphone records meanwhile (48 kHz, AudioRecord) and each note's onset in the recording is placed on the
 * System.nanoTime clock with AudioRecord's own timestamp (capture time of a frame), so "send -> heard" is measured end to end,
 * including the speaker and the microphone path. Results: logcat tag midibn-lat ("acoustic ..." lines).
 */
public final class LatencyProbeReceiver extends BroadcastReceiver {
    private static final String TAG = "midibn-lat";
    private static final int RATE = 48000;

    private static String outputBefore;   // the output entry selected before "setup" (restored by "teardown")

    /** --es action setup: output = the built-in synth, "Latency probe" ticked, MIDI In on. --es action teardown: undoes it. */
    private static void setupOrTeardown(Context context, String action) {
        if ("enable".equals(action) || "disable".equals(action)) {   // the virtual device appears in the MIDI list a moment later
            context.getPackageManager().setComponentEnabledSetting(new android.content.ComponentName(context, LatencyProbeService.class),
                "enable".equals(action) ? android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_ENABLED
                                        : android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_DEFAULT,
                android.content.pm.PackageManager.DONT_KILL_APP);
            Log.i(TAG, action + "d the latency probe device");
            return;
        }
        PlayerHost host = PlayerHost.get(context.getApplicationContext());
        org.midibottleneck.core.PlayerBridge bridge = host.bridge();
        bridge.snapshot();
        String[] outputs = OutputChoice.items(bridge.t[org.midibottleneck.core.PlayerBridge.T_OUTPUT_ITEMS]);
        int selected = (int) bridge.n[org.midibottleneck.core.PlayerBridge.N_OUTPUT_SELECTED];
        String[] inputs = bridge.liveItems();
        int probe = -1;
        for (int i = 0; i < inputs.length; i++) if (inputs[i].contains("Latency probe")) probe = i;
        if ("setup".equals(action)) {
            outputBefore = OutputChoice.textAt(outputs, selected);
            int synth = OutputChoice.indexOf(outputs, "Built-in synth (Sonivox)");
            if (bridge.liveOn()) host.midiInTurnOff();
            if (synth > 0 && synth != selected) bridge.selectOutput(synth);
            if (probe < 0) { Log.e(TAG, "setup: \"Latency probe\" is not in the MIDI In list (enable LatencyProbeService)"); return; }
            for (int i = 0; i < inputs.length; i++) {
                boolean ticked = inputs[i].startsWith("1");
                if ((i == probe) != ticked) bridge.liveToggle(i);
            }
            host.midiInTurnOn(new Runnable() {
                @Override public void run() { Log.i(TAG, "setup: MIDI In on = " + host.bridge().liveOn() + "; problem: " + host.midiInProblem()); }
            });
        } else {
            long[] st = org.midibottleneck.core.route.SynthMidiRoute.statistics();
            if (st != null && st.length >= org.midibottleneck.core.route.SynthMidiRoute.STAT_COUNT) {
                Log.i(TAG, "teardown stats: underruns " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_UNDERRUNS]
                    + ", slow buffers " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_SLOW_BUFFERS]
                    + ", late events " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_LATE_EVENTS]
                    + ", render calls " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_BUFFERS]
                    + ", render us total " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_RENDER_US]
                    + ", fixed delay us " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_EVENT_DELAY_US]
                    + ", stream " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_STREAM_RATE] + " Hz low-latency " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_LOW_LATENCY]
                    + ", out latency us " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_OUT_LATENCY_US]
                    + ", MIDI In notes " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_MIDI_IN_NOTES]
                    + " average us " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_MIDI_IN_AVERAGE_US]
                    + " best " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_MIDI_IN_BEST_US]
                    + " worst " + st[org.midibottleneck.core.route.SynthMidiRoute.STAT_MIDI_IN_WORST_US]);
            }
            host.midiInTurnOff();
            if (probe >= 0 && inputs[probe].startsWith("1")) bridge.liveToggle(probe);
            if (outputBefore != null) {
                int p = outputBefore.isEmpty() ? 0 : OutputChoice.indexOf(outputs, outputBefore);
                if (p >= 0) bridge.selectOutput(p);
            }
            Log.i(TAG, "teardown: MIDI In off, output back to \"" + outputBefore + "\"");
        }
    }

    /** --es action bytes --es hex F07E7F0901F7,C005: those bytes at once through the virtual device, one send per part ({@link ProbeBytes}). */
    private static void sendBytes(String hex) {
        final byte[][] parts;
        try { parts = ProbeBytes.parse(hex); }
        catch (IllegalArgumentException e) { Log.e(TAG, "bytes: ERROR " + e.getMessage() + "; nothing sent"); return; }
        final MidiReceiver out = LatencyProbeService.output();
        if (out == null) { Log.e(TAG, "bytes: ERROR the virtual device is not open (turn MIDI In on with \"Latency probe\" ticked)"); return; }
        try { for (byte[] p : parts) out.send(p, 0, p.length, System.nanoTime()); }
        catch (java.io.IOException e) { Log.e(TAG, "bytes: ERROR " + e); return; }
        Log.i(TAG, "bytes: sent " + parts.length + " part(s)");
    }

    @Override public void onReceive(Context context, Intent intent) {
        String action = intent.getStringExtra("action");
        if (intent.hasExtra("output")) {   // Sound output for this run only (0 Automatic, 1 AAudio, 2 OpenSL ES; not saved)
            org.midibottleneck.core.route.SynthMidiRoute.setSoundOutput(intent.getIntExtra("output", 0));
        }
        if (intent.hasExtra("buffer")) {   // Sound buffer for this run only (1, 2, 4; not saved)
            org.midibottleneck.core.route.SynthMidiRoute.setBufferScale(intent.getIntExtra("buffer", 1));
        }
        if ("bytes".equals(action)) { sendBytes(intent.getStringExtra("hex")); return; }
        if (action != null) { setupOrTeardown(context, action); return; }
        final int count = Math.max(1, Math.min(200, intent.getIntExtra("count", 20)));
        final int gap = Math.max(300, Math.min(5000, intent.getIntExtra("gap", 700)));
        final int note = Math.max(0, Math.min(127, intent.getIntExtra("note", 60)));
        final boolean record = intent.getBooleanExtra("record", false);
        final PendingResult pending = goAsync();
        new Thread(new Runnable() {
            @Override public void run() {
                try { probe(count, gap, note, record); } catch (Throwable t) { Log.e(TAG, "probe failed", t); }
                finally { pending.finish(); }
            }
        }, "midibn-latency-probe").start();
    }

    private static void probe(int count, int gap, int note, boolean record) throws Exception {
        MidiReceiver out = LatencyProbeService.output();
        if (out == null) { Log.e(TAG, "probe: the virtual device is not open (turn MIDI In on with \"Latency probe\" ticked)"); return; }
        AudioRecord rec = null;
        final short[] audio = new short[RATE * (count * gap / 1000 + 3)];
        final int[] filled = {0};
        final long[] stampFrame = {-1}, stampNs = {0};
        Thread reader = null;
        if (record) {
            int min = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            rec = new AudioRecord(MediaRecorder.AudioSource.UNPROCESSED, RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, Math.max(min, RATE / 5) * 2);
            if (rec.getState() != AudioRecord.STATE_INITIALIZED) {
                rec.release();
                rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, Math.max(min, RATE / 5) * 2);
            }
            rec.startRecording();
            final AudioRecord r = rec;
            reader = new Thread(new Runnable() {
                @Override public void run() {
                    AudioTimestamp ts = new AudioTimestamp();
                    while (filled[0] < audio.length) {
                        int n = r.read(audio, filled[0], Math.min(1024, audio.length - filled[0]));
                        if (n <= 0) break;
                        filled[0] += n;
                        if (r.getTimestamp(ts, AudioTimestamp.TIMEBASE_MONOTONIC) == AudioRecord.SUCCESS) { stampFrame[0] = ts.framePosition; stampNs[0] = ts.nanoTime; }
                    }
                }
            }, "midibn-latency-rec");
            reader.start();
            Thread.sleep(800);   // noise floor first
        }
        long[] sent = new long[count];
        byte[] on = {(byte) 0x90, (byte) note, 127}, off = {(byte) 0x80, (byte) note, 0};
        for (int i = 0; i < count; i++) {
            long t = System.nanoTime();
            out.send(on, 0, 3, t);
            sent[i] = t;
            Thread.sleep(150);
            out.send(off, 0, 3, System.nanoTime());
            Thread.sleep(gap - 150);
        }
        Log.i(TAG, "probe: sent " + count + " notes");
        if (rec == null) return;
        Thread.sleep(600);
        rec.stop();
        reader.join(2000);
        rec.release();
        if (stampFrame[0] < 0) { Log.e(TAG, "acoustic: AudioRecord gave no timestamp"); return; }
        // frame f was captured at stampNs + (f - stampFrame) / RATE
        int n = filled[0];
        int floorEnd = Math.min(n, RATE * 6 / 10);
        double sq = 0;
        int peakNoise = 0;
        for (int i = 0; i < floorEnd; i++) { sq += (double) audio[i] * audio[i]; peakNoise = Math.max(peakNoise, Math.abs(audio[i])); }
        double rms = Math.sqrt(sq / Math.max(1, floorEnd));
        int threshold = (int) Math.max(peakNoise * 3.0, rms * 12.0);
        threshold = Math.max(threshold, 300);
        double[] lat = new double[count];
        int found = 0;
        for (int i = 0; i < count; i++) {
            long startFrame = stampFrame[0] + (sent[i] - stampNs[0]) * RATE / 1000000000L;
            int from = (int) Math.max(0, startFrame), to = (int) Math.min(n, startFrame + RATE * (gap - 50) / 1000);
            int hit = -1;
            for (int f = from; f < to; f++) if (Math.abs(audio[f]) > threshold) { hit = f; break; }
            if (hit < 0) { Log.i(TAG, "acoustic note " + i + ": not heard"); continue; }
            double ms = (hit - startFrame) * 1000.0 / RATE;
            lat[found++] = ms;
            Log.i(TAG, String.format(Locale.ROOT, "acoustic note %d: sent -> heard %.1f ms", i, ms));
        }
        if (found == 0) { Log.i(TAG, "acoustic: no note heard (threshold " + threshold + ", noise rms " + (int) rms + ")"); return; }
        double[] got = Arrays.copyOf(lat, found);
        Arrays.sort(got);
        Log.i(TAG, String.format(Locale.ROOT, "acoustic summary: %d of %d heard, median %.1f ms, best %.1f, worst %.1f (threshold %d, noise rms %d)",
            found, count, got[found / 2], got[0], got[found - 1], threshold, (int) rms));
    }
}

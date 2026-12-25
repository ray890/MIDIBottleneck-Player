package org.midibottleneck.player;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.util.Log;

/**
 * debug builds only (see src/debug/AndroidManifest.xml). Sets the Sonivox queue size and the lateness-limit prototype
 * without touching the screen, for measuring helpers (no root needed; the app need not be open, the broadcast starts its process):
 *
 *   adb shell am broadcast -n org.midibottleneck.player/org.midibottleneck.player.SynthQueueDebugReceiver --ei lateMs 200
 *   adb shell am broadcast -n org.midibottleneck.player/org.midibottleneck.player.SynthQueueDebugReceiver --ei queue 1000
 *
 * lateMs: the lateness limit in milliseconds (0 = off); queue: the queue size in messages (64 to 400,000). Both are remembered like
 * the settings of the Synth tab. The answer is in logcat, tag midibn-svq: adb logcat -d -s midibn-svq
 */
public final class SynthQueueDebugReceiver extends BroadcastReceiver {
    private static final String TAG = "midibn-svq";

    @Override public void onReceive(Context context, Intent intent) {
        Context app = context.getApplicationContext();
        if (intent.hasExtra("lateMs")) {
            SynthHooks.setLateDropMs(app, intent.getIntExtra("lateMs", 0));
            Log.i(TAG, "lateness limit set to " + SynthHooks.lateDropMs(app) + " ms (0 = off)");
        }
        if (intent.hasExtra("queue")) {
            SynthHooks.setQueueSize(app, intent.getIntExtra("queue", 6000));
            Log.i(TAG, "queue size set to " + SynthHooks.queueSize(app) + " messages");
        }
        // (measurement aid, debug builds only): "Keep each audio block on time" (keepBlock 0/1), the event buffer's
        // "When full" (full 0 to 4, the order of SynthMidiRoute.FULL_*), the voice limit (voices), all remembered like the Synth
        // tab's own changes; "stats" writes the counters a measurement reads (the held-back blocks are in the synthlog line).
        boolean did = intent.hasExtra("lateMs") || intent.hasExtra("queue");
        if (intent.hasExtra("keepBlock")) {
            SynthHooks.setKeepBlockOnTime(app, intent.getIntExtra("keepBlock", 0) == 1);
            Log.i(TAG, "keep each audio block on time: " + SynthHooks.keepBlockOnTime(app));
            did = true;
        }
        if (intent.hasExtra("full")) {
            int[] e = org.midibottleneck.core.route.SynthMidiRoute.eventBuffer();
            org.midibottleneck.core.route.SynthMidiRoute.setEventBufferChoices(intent.getIntExtra("full", e[4]), e[5], e[6], e[7], e[8]);
            SynthHooks.saveEventBuffer(AppPrefs.get(app));
            Log.i(TAG, "when full: " + org.midibottleneck.core.route.SynthMidiRoute.eventBuffer()[4]);
            did = true;
        }
        if (intent.hasExtra("voices")) {
            org.midibottleneck.core.route.SynthMidiRoute.setVoiceLimit(intent.getIntExtra("voices", 64));
            SynthRestore.save(app);
            Log.i(TAG, "voice limit: " + org.midibottleneck.core.route.SynthMidiRoute.settings()[1]);
            did = true;
        }
        // the Synth tab's own calls for "Mono", "16,000 Hz" and "Sound buffer" (mono 0/1, rate16 0/1, buffer = the scale),
        // to change them at a known moment of a playing song.
        if (intent.hasExtra("mono") || intent.hasExtra("rate16")) {
            boolean mono = intent.hasExtra("mono");
            String problem = SynthHooks.setSpeed(app, mono, intent.getIntExtra(mono ? "mono" : "rate16", 0) == 1);
            Log.i(TAG, (mono ? "mono" : "rate16") + " set" + (problem == null ? "" : ": " + problem));
            did = true;
        }
        if (intent.hasExtra("buffer")) {
            org.midibottleneck.core.route.SynthMidiRoute.setBufferScale(intent.getIntExtra("buffer", 1));
            Log.i(TAG, "sound buffer set");
            did = true;
        }
        if (intent.hasExtra("stats")) {
            long[] s = org.midibottleneck.core.route.SynthMidiRoute.statistics();
            if (s == null) Log.i(TAG, "stats: no synth running");
            else Log.i(TAG, "stats: notPlayedQueue " + (s[9] + s[91] + s[94] + s[97]) + " notPlayedEvbuf " + s[72] + " noOutput " + s[105]
                    + " gaps " + (s[108] + s[109]) + " peakVoices " + s[43] + " voiceLimit " + s[1] + " bytesRendered " + s[14]
                    + " evbufWaits " + s[69] + " notesDropped " + s[39]
                    + " late " + s[org.midibottleneck.core.route.SynthMidiRoute.STAT_LATE_EVENTS]
                    + " lateMaxMs " + s[org.midibottleneck.core.route.SynthMidiRoute.STAT_LATE_MAX_US] / 1000);
            did = true;
        }
        if (!did)
            Log.i(TAG, "nothing to do: queue size " + SynthHooks.queueSize(app) + " messages, lateness limit " + SynthHooks.lateDropMs(app) + " ms");
    }
}

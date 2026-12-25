package org.midibottleneck.player;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * DEBUG BUILDS ONLY (this file is in the debug source set; the release APK never contains it). Shows the synth tab with
 * SAMPLE numbers so a picture of every state can be taken on an emulator, where no synth is playing. The numbers are made up
 * for the picture and are never used by the real app: the real tab reads the synth ({@link SynthTabView#LIVE}).
 *
 * Start with: adb shell am start -n org.midibottleneck.player/.SynthTabDemoActivity --es kind sonivox|bassmidi|none [--es clip none|growing|past] [--ei voices N]
 * (the package name has the ".android6" suffix in that build).
 */
public class SynthTabDemoActivity extends SynthSettingsActivity {
    private String kind() { String k = getIntent().getStringExtra("kind"); return k == null ? "sonivox" : k; }

    private String clip() { String k = getIntent().getStringExtra("clip"); return k == null ? "none" : k; }

    /** (pictures of the extreme colour): --ei voices N sets the sample voice limit (the event buffer size is the app's own setting). */
    private int voices() { return getIntent().getIntExtra("voices", 256); }

    @Override int kindNow() {
        String k = kind();
        return k.equals("bassmidi") ? SynthTab.BASSMIDI : (k.equals("none") ? SynthTab.NONE : SynthTab.SONIVOX);
    }

    @Override SynthTabView.Feed feed() {
        final boolean running = kind().equals("sonivox");
        final String clip = clip();
        return new SynthTabView.Feed() {
            private int calls;
            @Override public long[] stats() {
                if (!running) return null;
                long[] st = new long[SynthMidiRoute.STAT_COUNT];
                st[SynthMidiRoute.STAT_SAMPLE_RATE] = 22050;
                st[SynthMidiRoute.STAT_BUFFER_FRAMES] = 512;
                st[SynthMidiRoute.STAT_BUFFER_COUNT] = 3;
                st[SynthMidiRoute.STAT_QUEUE_TENTHS_MS] = 350;
                st[SynthMidiRoute.STAT_BLOCKS] = 48000;
                st[SynthMidiRoute.STAT_BUFFERS] = 12169;
                st[SynthMidiRoute.STAT_RENDER_US] = 12169L * 3600;           // 15.5 % of a 23.2 ms buffer
                st[SynthMidiRoute.STAT_MAX_RENDER_US] = 11200;               // 48.3 %
                st[SynthMidiRoute.STAT_DRAIN_US] = 8000000;
                st[SynthMidiRoute.STAT_MAX_DRAIN_US] = 900;
                st[SynthMidiRoute.STAT_MIX_US] = 30000000;
                st[SynthMidiRoute.STAT_RING_CAPACITY] = 65536;
                st[SynthMidiRoute.STAT_RING_PENDING] = 1310;
                st[SynthMidiRoute.STAT_QUEUE_LIMIT] = 6000; st[SynthMidiRoute.STAT_QUEUE_WANTED] = 6000; st[SynthMidiRoute.STAT_QUEUE_PENDING] = 120; st[SynthMidiRoute.STAT_QUEUE_PEAK] = 800;   // sample
                st[SynthMidiRoute.STAT_BYTES_IN] = 482113;
                st[SynthMidiRoute.STAT_BYTES_RENDERED] = 481900;
                st[SynthMidiRoute.STAT_VOICES] = 38;
                st[SynthMidiRoute.STAT_VOICE_LIMIT] = voices();
                st[SynthMidiRoute.STAT_MAX_VOICES] = 65535;   // the build maximum since an earlier change
                st[SynthMidiRoute.STAT_PEAK_VOICES] = 71;
                st[SynthMidiRoute.STAT_NOTES_STOLEN] = 12;
                st[SynthMidiRoute.STAT_SINK_KIND] = 2;
                st[SynthMidiRoute.STAT_SESSION_ID] = 4711;
                st[SynthMidiRoute.STAT_CALLBACK_FRAMES] = 128;
                st[SynthMidiRoute.STAT_QUEUE_FRAMES] = 768;
                st[SynthMidiRoute.STAT_UNDERRUNS] = 0;
                st[SynthMidiRoute.STAT_SOUND_OUTPUT] = 1;
                st[SynthMidiRoute.STAT_BUFFER_SCALE] = 1;
                st[SynthMidiRoute.STAT_LIBRARY_VERSION] = (3L << 24) | (6L << 16);
                st[SynthMidiRoute.STAT_TIMED_EVENTS] = 1;
                st[SynthMidiRoute.STAT_EVENT_DELAY_US] = 20000;
                st[SynthMidiRoute.STAT_GOVERNOR_ON] = 1;
                st[SynthMidiRoute.STAT_LIMITER_ON] = 1;
                st[SynthMidiRoute.STAT_LIMITED_BLOCKS] = 4021;
                st[SynthMidiRoute.STAT_PEAK] = calls < 2 ? 19000 : 5177;      // -4.7 dB once, then -16 dB
                if (!clip.equals("none")) {
                    st[SynthMidiRoute.STAT_CLIP_BUFFERS] = clip.equals("growing") ? (calls < 30 ? 3 + calls : 33) : 3;
                    st[SynthMidiRoute.STAT_CLIP_LEVEL_MILLI] = 1320;
                    st[SynthMidiRoute.STAT_CLIP_SAMPLES] = 412;
                    st[SynthMidiRoute.STAT_PEAK] = clip.equals("growing") && calls < 30 ? 32768 : 5177;
                }
                return st;
            }
            @Override public int[] meter() {
                if (!running) return null;
                long[] st = stats();
                calls++;
                return new int[] { (int) (st[SynthMidiRoute.STAT_PEAK] * 100 / 32768), (int) st[SynthMidiRoute.STAT_CLIP_BUFFERS], (int) st[SynthMidiRoute.STAT_CLIP_SAMPLES] };
            }
            @Override public int[] settings() { return new int[] { 80, voices(), 1, 1, 85, 65535, 1, 1, 1 }; }   // [5]: the voice maximum (65,535 since an earlier change)
            @Override public String dlsName() { return running ? "GeneralUser-GS.dls" : null; }
        };
    }

    @Override SynthTabView.BassSource bassSource() {
        if (!kind().equals("bassmidi")) return null;
        return new SynthTabView.BassSource() {
            @Override public SynthTabModel model() {
                CompanionStatus s = new CompanionStatus();
                s.queueDepth = 128; s.queueLimit = 4096; s.queuePeak = 900; s.queueAgeMs = 12;
                s.accepted = 91234; s.dropped = 0; s.blockedMs = 0; s.refused = 0; s.lostNoteOffs = 0;
                s.delayTenthMs = 58; s.late = 0; s.maxLateTenthMs = 0;
                s.cpuTenthPct = 184; s.renderTenthPct = 96; s.voices = 142; s.voiceLimit = 1000; s.outputGaps = 0;
                s.policy = CompanionStatus.POLICY_DROP; s.flags = CompanionStatus.FLAG_RUNNING | CompanionStatus.FLAG_ASYNC;
                s.hasV2 = true; s.flags |= CompanionStatus.FLAG_FONTS_READY; s.fontsEnabled = 2; s.fontsLoaded = 2; s.fontLoadMs = 3200;
                s.sampleRate = 48000; s.bufferMs = 40; s.blockFrames = 480; s.deviceLatencyMs = 31; s.fixedDelayTenthMs = 100;
                s.renderAvgTenthPct = 96; s.renderPeakTenthPct = 412; s.slowBlocks = 0; s.renderAheadTenthMs = 380; s.renderTargetTenthMs = 400;
                s.levelRmsTenthPct = 90; s.peakTenthPct = 620; s.peakOutTenthPct = 540; s.clippedBlocks = 0; s.flags2 = CompanionStatus.F2_LIMITER_ON; s.volumePct = 100;
                CompanionStatusState.Snapshot snap = new CompanionStatusState.Snapshot(s, 120, true, CompanionStatusState.LINK_OPEN, 4812, 0, 0, 0, 0, 0, 0, 900, 1);
                return SynthTabText.bass(CompanionSynthModel.from(snap, false, 0));
            }
        };
    }
}

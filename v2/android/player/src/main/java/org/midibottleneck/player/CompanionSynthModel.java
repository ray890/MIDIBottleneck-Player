package org.midibottleneck.player;

import java.util.Locale;

/**
 * Everything the BASSMIDI Synth companion reports, in units a screen can show. Built from the latest status
 * message by {@link #from}; immutable; plain Java (host-tested). The synth tab of the player ({@code }) reads this
 * and draws what it wants; nothing here is invented: every number is a field of a status message the companion really sent
 * (or a counter the player kept itself), and when no fresh message exists {@link #available} is false and the only thing to
 * show is {@link #message}.
 *
 * "Fresh" means the latest message is at most {@link CompanionStatusState#STALE_MS} (2 s) old.
 *
 * Groups of fields (percent values are plain percent, e.g. 12.3 means 12.3 percent; times are milliseconds):
 * <ul>
 * <li><b>Link</b>: {@link #link}, {@link #available}, {@link #extended}, {@link #message}, {@link #ageMs}.</li>
 * <li><b>Ready</b>: {@link #fontsLoading}, {@link #fontsReady}, {@link #readyCount}, {@link #readyEvents}, soundfont counts and
 *     {@link #fontLoadMs}, {@link #samplesLoading}.</li>
 * <li><b>Output</b>: {@link #sampleRate}, {@link #bufferMs}, {@link #blockFrames}, {@link #deviceLatencyMs}, {@link #fixedDelayMs}.</li>
 * <li><b>Load</b>: {@link #renderAvgPercent} and {@link #renderPeakPercent} (rendering time as a share of the buffer block, the key
 *     figure: over 100 the sound breaks up), {@link #renderBusyPercent}, {@link #cpuPercent}, {@link #slowBlocks}, {@link #voices}.</li>
 * <li><b>Queue and buffer fill</b>: {@link #queueDepth} of {@link #queueLimit}, {@link #bufferAheadMs} of {@link #bufferTargetMs}.</li>
 * <li><b>Not played</b>: {@link #dropped}, {@link #refused}, {@link #late}, {@link #lostNoteOffs}, {@link #outputGaps}.</li>
 * <li><b>Level</b>: {@link #levelDb}, {@link #peakDb}, {@link #peakOutDb}, {@link #clippedBlocks}, the limiter.</li>
 * <li><b>Errors</b>: {@link #errorCode}, {@link #errorSentence}, {@link #errorDetails}.</li>
 * </ul>
 * Fields marked "(version 2)" are zero / false / empty when {@link #extended} is false (an older companion app).
 */
final class CompanionSynthModel {
    /** Where the status link stands: one of the {@code CompanionStatusState.LINK_*} values. */
    final int link;
    /** True when a fresh status message exists: every figure below is current. When false, show {@link #message} only. */
    final boolean available;
    /** True when the companion sends the version-2 figures; false for an older companion app (those fields are then zero). */
    final boolean extended;
    /** One plain sentence for when there is no status ("No status from the synth. ..."); empty when {@link #available}. */
    final String message;
    /** Age of the latest message in milliseconds (0 when none yet). */
    final long ageMs;

    // ---- ready and soundfonts
    /** The companion is loading soundfonts now (nothing plays yet, messages wait and are applied afterwards). */
    final boolean fontsLoading;
    /** The synth is running with its soundfonts loaded (version 2). */
    final boolean fontsReady;
    /** The synth reports "starting" (version 1 flag): not playing yet. */
    final boolean starting;
    /** Soundfonts switched on / loaded / refused (version 2). */
    final int fontsEnabled, fontsLoaded, fontsFailed;
    /** How long the last soundfont load took, ms (version 2; 0 = none yet). */
    final long fontLoadMs;
    /** Soundfont samples still being read in the background (version 2). */
    final long samplesLoading;
    /** How many times a load has finished since the companion started (version 2, wraps at 16384). */
    final int readyCount;
    /** The "ready" events seen by the player since the link opened (a load finished or the synth restarted). Poll it for a change. */
    final int readyEvents;

    // ---- output
    /** Real output sample rate in Hz, the "Sound buffer" setting in ms, render block in frames, device latency in ms (version 2). */
    final long sampleRate, bufferMs, blockFrames, deviceLatencyMs;
    /** Fixed delay between a message's stamp and its sound, ms (version 2). */
    final double fixedDelayMs;
    /** Mean time from a message's arrival to its sound over the last interval, ms. */
    final double meanDelayMs;

    // ---- load
    /** Average render time of one block as a share of the block's duration, percent, over the last interval (version 2). 100 = no room left. */
    final double renderAvgPercent;
    /** The slowest block of the last interval, same unit (version 2). Above 100 a block took longer than it lasts. */
    final double renderPeakPercent;
    /** Share of time the render thread was busy, percent (version 1; includes applying messages). */
    final double renderBusyPercent;
    /** BASS's own processor load, percent. */
    final double cpuPercent;
    /** Blocks that took longer than their own duration, total (version 2). */
    final long slowBlocks;
    /** Voices sounding now, and the voice limit. */
    final long voices, voiceLimit, voiceLimitNow;   // voiceLimitNow: 0 = not lowered by the automatic voice limit

    // ---- queue and buffer fill
    /** Messages waiting in the synth buffer, its limit, the most waiting since the last message, the age of the oldest (ms), and the BUSY flag. */
    final long queueDepth, queueLimit, queuePeak, queueAgeMs;
    final boolean busy;
    /** queueDepth as a percent of queueLimit (0 when there is no limit). */
    final double queueFillPercent;
    /** Sound rendered ahead of what is playing, and the amount the renderer tries to keep (ms, version 2); fill = ahead / target. */
    final double bufferAheadMs, bufferTargetMs;
    final double bufferFillPercent;

    // ---- not played, timing
    /** Totals since the synth's last "Reset counters" (or its start). */
    final long accepted, dropped, refused, late, lostNoteOffs, outputGaps, blockedMs;
    /** "Why the sound gapped": the gaps by reason (since the player's reset), the newest reason (0 none, 1 slow block, 2 too little prepared, 3 output ran dry); false = an older companion that does not report it. */
    final boolean gapReasonReported;
    final long gapsSlow, gapsLittle, gapsDry;
    final int lastGapReason;
    /** Worst lateness of a message, ms, over the whole session. */
    final double worstLateMs;
    /** The player's own counter: how long it held its sending because the synth said BUSY (ms; -1 = not counted), and whether it holds now. */
    final long heldMs;
    final boolean holding;
    /** the holds by the send limit and by a busy synth, counted apart, and the send limit used. */
    final HeldFigures figures;

    // ---- level (version 2)
    /** RMS level of the output, dB relative to full scale (floor -120). */
    final double levelDb;
    /** Highest sample after volume and before the limiter, as percent of full scale and dB (over 100 / 0 dB = would clip). */
    final double peakPercent, peakDb;
    /** Highest sample of the final output, percent and dB. */
    final double peakOutPercent, peakOutDb;
    /** Blocks that went above full scale, total. */
    final long clippedBlocks;
    /** The synth's limiter is on, is reducing the sound now, and its deepest reduction in the last interval (dB, positive). */
    final boolean limiterOn, limiting;
    final double limiterReductionDb;

    // ---- settings and state the synth reports (version 2)
    final boolean asyncOn, effectsOn, foreground, clockFallback, volumeBoost;
    final long volumePercent;
    /** MIDI state messages the companion re-applied by itself after loading or after losing messages (total). */
    final long stateRestored;
    /** Companion process number (changes when it restarts). */
    final long bootId;

    // ---- errors
    /** {@code CompanionStatus.ERR_*}: 0 none. */
    final int errorCode;
    /** The plain sentence of the companion's error (empty: none) and the technical detail below it (may be empty). */
    final String errorSentence, errorDetails;
    final long bassError;

    // ---- event buffer (version 3; zero and not reported for an older companion)
    /** True when the companion sent the event buffer figures (version 3). False: show "not reported", never zeros. */
    final boolean eventBufferReported;
    /** The buffer size, messages waiting now, and the most that waited at once. */
    final long evSize, evFill, evPeak;
    /** Wait mode (else Drop), moved on by the audio thread (else its own event thread), OmniMIDI timing. */
    final boolean evWait, evAudioThread, evOmni;
    /** the companion says whether Keep each audio block on time is on (read only here; it is set in the MIDIBottleneck Synth app). */
    final boolean keepBlockReported, keepBlock;
    /** Accepted into the buffer; dropped because it was full; times a sender waited; total and longest wait (ms); waits that hit the time limit; waits cut short by stop. */
    final long evQueued, evDropped, evWaited, evWaitTotalMs, evWaitMaxMs, evTimedOut, evAborted;
    /** Messages the synth has handed to BASSMIDI so far (a running number; for the player-side gate). Valid only when {@link #eventBufferReported}. */
    final long appliedMessages;

    // ---- version 4 (shows them; zero and not reported for an older companion)
    /** True when the companion sent the version-4 block. */
    final boolean v4;
    /** BASS's own CPU reading of the stream, live (percent of real time); the render-time limit in force (0 = off). */
    final double streamCpuPercent;
    final long cpuLimitPercent;
    /** The companion's measured stages (ms): arrival to applied, applied to speaker (estimate), the total; the live margin. */
    final double latQueueMs, latOutMs, latTotalMs, liveMarginMs;

    private CompanionSynthModel(CompanionStatusState.Snapshot snap, boolean holding, long heldMs, HeldFigures figures) {
        this.figures = figures == null ? HeldFigures.NONE : figures;
        final CompanionStatus s = snap != null && snap.fresh ? snap.status : null;
        final long[] r = s == null ? null : rebase(s);
        v4 = s != null && s.hasV4;
        streamCpuPercent = v4 ? s.streamCpuTenthPct / 10.0 : 0;
        cpuLimitPercent = v4 ? s.cpuLimitPct : 0;
        latQueueMs = v4 ? s.latQueueTenthMs / 10.0 : 0;
        latOutMs = v4 ? s.latOutTenthMs / 10.0 : 0;
        latTotalMs = v4 ? s.latTotalTenthMs / 10.0 : 0;
        liveMarginMs = v4 ? s.liveMarginTenthMs / 10.0 : 0;
        link = snap == null ? CompanionStatusState.LINK_NONE : snap.link;
        available = s != null;
        extended = s != null && s.hasV2;
        message = available ? "" : CompanionStatsText.message(snap);
        ageMs = snap == null ? 0 : snap.ageMs;
        readyEvents = snap == null ? 0 : snap.readyEvents;
        this.holding = holding;
        this.heldMs = heldMs;
        worstLateMs = snap == null || (r != null && !grew(r, 0)) ? 0 : snap.worstLateTenthMs / 10.0;
        if (s == null) {
            fontsLoading = fontsReady = starting = busy = limiterOn = limiting = asyncOn = effectsOn = foreground = clockFallback = volumeBoost = false;
            fontsEnabled = fontsLoaded = fontsFailed = readyCount = errorCode = 0;
            fontLoadMs = samplesLoading = sampleRate = bufferMs = blockFrames = deviceLatencyMs = 0;
            fixedDelayMs = meanDelayMs = renderAvgPercent = renderPeakPercent = renderBusyPercent = cpuPercent = 0;
            slowBlocks = voices = voiceLimit = voiceLimitNow = queueDepth = queueLimit = queuePeak = queueAgeMs = 0;
            queueFillPercent = bufferAheadMs = bufferTargetMs = bufferFillPercent = 0;
            accepted = dropped = refused = late = lostNoteOffs = outputGaps = blockedMs = 0;
            gapReasonReported = false; gapsSlow = gapsLittle = gapsDry = 0; lastGapReason = 0;
            levelDb = peakDb = peakOutDb = -120;
            peakPercent = peakOutPercent = 0;
            clippedBlocks = volumePercent = stateRestored = bootId = bassError = 0;
            eventBufferReported = evWait = evAudioThread = evOmni = keepBlockReported = keepBlock = false;
            evSize = evFill = evPeak = evQueued = evDropped = evWaited = evWaitTotalMs = evWaitMaxMs = evTimedOut = evAborted = appliedMessages = 0;
            limiterReductionDb = 0;
            errorSentence = errorDetails = "";
            return;
        }
        final boolean v2 = s.hasV2;
        starting = (s.flags & CompanionStatus.FLAG_STARTING) != 0;
        fontsLoading = (s.flags & CompanionStatus.FLAG_LOADING) != 0;
        fontsReady = (s.flags & CompanionStatus.FLAG_FONTS_READY) != 0;
        busy = s.busy();
        asyncOn = (s.flags & CompanionStatus.FLAG_ASYNC) != 0;
        fontsEnabled = s.fontsEnabled; fontsLoaded = s.fontsLoaded; fontsFailed = s.fontsFailed;
        fontLoadMs = s.fontLoadMs; samplesLoading = s.samplesLoading; readyCount = (int) s.readyCount;
        sampleRate = s.sampleRate; bufferMs = s.bufferMs; blockFrames = s.blockFrames; deviceLatencyMs = s.deviceLatencyMs;
        fixedDelayMs = s.fixedDelayTenthMs / 10.0;
        meanDelayMs = s.delayTenthMs / 10.0;
        renderAvgPercent = s.renderAvgTenthPct / 10.0;
        renderPeakPercent = s.renderPeakTenthPct / 10.0;
        renderBusyPercent = s.renderTenthPct / 10.0;
        cpuPercent = s.cpuTenthPct / 10.0;
        slowBlocks = r[7];
        voices = s.voices; voiceLimit = s.voiceLimit; voiceLimitNow = s.voiceLimitNow;
        queueDepth = s.queueDepth; queueLimit = s.queueLimit; queuePeak = !grew(r, 0) ? 0 : Math.max(s.queuePeak, snap.mostWaiting); queueAgeMs = s.queueAgeMs;
        queueFillPercent = s.queueLimit > 0 ? Math.min(100.0, s.queueDepth * 100.0 / s.queueLimit) : 0;
        bufferAheadMs = s.renderAheadTenthMs / 10.0;
        bufferTargetMs = s.renderTargetTenthMs / 10.0;
        // not clamped: the renderer renders a whole block whenever it is below its target, so up to one block more than the target can be ahead
        bufferFillPercent = s.renderTargetTenthMs > 0 ? s.renderAheadTenthMs * 100.0 / s.renderTargetTenthMs : 0;
        accepted = r[0]; dropped = r[1]; refused = r[2]; late = r[3]; lostNoteOffs = r[4];
        outputGaps = r[5]; blockedMs = r[6];
        gapReasonReported = s.hasV8;
        gapsSlow = r[15]; gapsLittle = r[16]; gapsDry = r[17]; lastGapReason = s.hasV8 ? s.lastGapReason : 0;
        levelDb = db(s.levelRmsTenthPct);
        peakPercent = s.peakTenthPct / 10.0; peakDb = db(s.peakTenthPct);
        peakOutPercent = s.peakOutTenthPct / 10.0; peakOutDb = db(s.peakOutTenthPct);
        clippedBlocks = r[8];
        limiterOn = (s.flags2 & CompanionStatus.F2_LIMITER_ON) != 0;
        limiting = (s.flags2 & CompanionStatus.F2_LIMITING) != 0;
        limiterReductionDb = s.limiterTenthDb / 10.0;
        effectsOn = (s.flags2 & CompanionStatus.F2_EFFECTS) != 0;
        clockFallback = (s.flags2 & CompanionStatus.F2_CLOCK_FALLBACK) != 0;
        foreground = (s.flags2 & CompanionStatus.F2_FOREGROUND) != 0;
        volumeBoost = (s.flags2 & CompanionStatus.F2_BOOST) != 0;
        volumePercent = s.volumePct;
        stateRestored = s.stateRestored;
        bootId = s.bootId;
        errorCode = v2 ? s.errorCode : 0;
        bassError = s.bassError;
        final boolean v3 = s.hasV3;
        eventBufferReported = v3;
        evSize = v3 ? s.evSize : 0; evFill = v3 ? s.evFill : 0; evPeak = v3 && grew(r, 9) ? s.evPeak : 0;
        evWait = v3 && (s.evFlags & CompanionStatus.EV_WAIT) != 0;
        keepBlockReported = s.hasV6 && (s.flags6 & CompanionStatus.F6_KEEP_BLOCK_REPORTED) != 0;
        keepBlock = keepBlockReported && (s.flags6 & CompanionStatus.F6_KEEP_BLOCK) != 0;
        evAudioThread = v3 && (s.evFlags & CompanionStatus.EV_AUDIO_THREAD) != 0;
        evOmni = v3 && (s.evFlags & CompanionStatus.EV_OMNI) != 0;
        evQueued = r[9]; evDropped = r[10]; evWaited = r[11];
        evWaitTotalMs = r[12]; evWaitMaxMs = v3 && grew(r, 11) ? s.evWaitMaxMs : 0;
        evTimedOut = r[13]; evAborted = r[14]; appliedMessages = v3 ? s.appliedMessages : 0;
        String text = v2 ? s.errorText : "";
        int at = text.indexOf(" Details:");
        String plain = at >= 0 ? text.substring(0, at).trim() : text.trim();
        String details = at >= 0 ? text.substring(at + " Details:".length()).trim() : "";
        if (plain.isEmpty() && errorCode != CompanionStatus.ERR_NONE) plain = defaultSentence(errorCode);
        errorSentence = plain;
        errorDetails = details;
    }

    // ---- statistics baseline: "Synth statistics reset on new playback and seek, like Live's"
    private static final int COUNTERS = 18;
    private static boolean resetPending;
    private static long[] base;
    private static long baseBoot;

    /** The next status message becomes the zero point of every running total (called on new playback and seek). */
    static synchronized void resetStatistics() { resetPending = true; }

    /** True when a session maximum may be shown: no baseline is active, or counter i grew since it. */
    private static boolean grew(long[] r, int i) { return r[COUNTERS] == 0 || r[i] != 0; }

    /** The companion's running totals minus the baseline; slot COUNTERS is 1 while a baseline is active. */
    private static synchronized long[] rebase(CompanionStatus s) {
        final boolean v3 = s.hasV3;
        final long[] raw = {s.accepted, s.dropped, s.refused, s.late, s.lostNoteOffs, s.outputGaps, s.blockedMs, s.slowBlocks, s.clippedBlocks,
                v3 ? s.evQueued : 0, v3 ? s.evDropped : 0, v3 ? s.evWaited : 0, v3 ? s.evWaitTotalMs : 0, v3 ? s.evTimedOut : 0, v3 ? s.evAborted : 0,
                s.hasV8 ? s.gapsSlow : 0, s.hasV8 ? s.gapsLittle : 0, s.hasV8 ? s.gapsDry : 0};
        if (resetPending) { base = raw.clone(); baseBoot = s.bootId; resetPending = false; }
        final long[] out = new long[COUNTERS + 1];
        if (base == null) { System.arraycopy(raw, 0, out, 0, COUNTERS); return out; }
        if (baseBoot != s.bootId) { base = new long[COUNTERS]; baseBoot = s.bootId; } // the companion restarted: its totals began at 0
        for (int i = 0; i < COUNTERS; i++) {
            if (raw[i] < base[i]) base[i] = 0; // a counter that fell was cleared by the companion: rebase to 0
            out[i] = raw[i] - base[i];
        }
        out[COUNTERS] = 1;
        return out;
    }

    /** Builds the model from the state's snapshot. {@code holding}/{@code heldMs}: the player's own hold counter (see CompanionStatsText). */
    static CompanionSynthModel from(CompanionStatusState.Snapshot snap, boolean holding, long heldMs) {
        return new CompanionSynthModel(snap, holding, heldMs, null);
    }

    /** the same with the send-limit and busy-synth figures kept apart. */
    static CompanionSynthModel from(CompanionStatusState.Snapshot snap, boolean holding, long heldMs, HeldFigures figures) {
        return new CompanionSynthModel(snap, holding, heldMs, figures);
    }

    /** A level in tenths of a percent of full scale as dB (floor -120). */
    static double db(long tenthPct) {
        if (tenthPct <= 0) return -120;
        return Math.max(-120, 20 * Math.log10(tenthPct / 1000.0));
    }

    /** A plain sentence for an error code when the companion sent none. */
    static String defaultSentence(int code) {
        switch (code) {
            case CompanionStatus.ERR_LIBS: return "The synth app is missing its sound engine files.";
            case CompanionStatus.ERR_OUTPUT: return "The synth app could not start its sound output.";
            case CompanionStatus.ERR_SYNTH: return "The synth app could not create its synthesizer.";
            case CompanionStatus.ERR_FONT: return "A soundfont could not be loaded by the synth app.";
            case CompanionStatus.ERR_NO_FONT: return "The synth app has no soundfont switched on, so it plays silence.";
            case CompanionStatus.ERR_ADVANCED: return "The synth app rejected its advanced settings and went back to the defaults for now; its saved settings are kept.";
            default: return "";
        }
    }

    /** True when the synth app reports a problem. */
    boolean hasError() { return errorCode != CompanionStatus.ERR_NONE; }

    /** A one-line summary for logs and tests. */
    @Override public String toString() {
        if (!available) return "CompanionSynthModel[" + message + "]";
        return String.format(Locale.US, "CompanionSynthModel[render %.1f%% (worst %.1f%%), voices %d/%d, queue %d/%d, fill %.0f%%, ready=%b events=%d, %d Hz]",
            renderAvgPercent, renderPeakPercent, voices, voiceLimit, queueDepth, queueLimit, bufferFillPercent, fontsReady, readyEvents, sampleRate);
    }
}

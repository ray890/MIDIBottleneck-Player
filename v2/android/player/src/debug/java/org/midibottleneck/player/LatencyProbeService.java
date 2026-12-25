package org.midibottleneck.player;

import android.media.midi.MidiDeviceService;
import android.media.midi.MidiReceiver;

/**
 * debug builds only (disabled by default, see src/debug/AndroidManifest.xml): a virtual MIDI device with one
 * output port. {@link LatencyProbeReceiver} sends notes through it; the player opens it as a MIDI In like a USB keyboard, so the
 * notes travel the same Android MIDI service path.
 */
public final class LatencyProbeService extends MidiDeviceService {
    private static volatile LatencyProbeService current;

    @Override public void onCreate() {
        super.onCreate();
        current = this;
    }

    @Override public void onDestroy() {
        if (current == this) current = null;
        super.onDestroy();
    }

    @Override public MidiReceiver[] onGetInputPortReceivers() { return new MidiReceiver[0]; }

    /** The receiver of the output port (what the player reads), or null when the service is not running. */
    static MidiReceiver output() {
        LatencyProbeService s = current;
        if (s == null) return null;
        MidiReceiver[] r = s.getOutputPortReceivers();
        return r != null && r.length > 0 ? r[0] : null;
    }
}

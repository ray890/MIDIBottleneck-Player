package org.midibottleneck.player;

import android.content.Context;
import android.content.Intent;
import android.media.audiofx.AudioEffect;

import org.midibottleneck.core.route.SynthMidiRoute;

/**
 * Lets equalizer apps (Poweramp Equalizer and others) see the built-in synth's sound. Android equalizers attach to an app's
 * audio through its audio session id, and learn about it from two system broadcasts that music players send:
 * OPEN_AUDIO_EFFECT_CONTROL_SESSION when the sound starts and CLOSE_AUDIO_EFFECT_CONTROL_SESSION when it stops, each with the
 * session id, this app's package name and the content type "music". The synth's native audio output supplies the id
 * ({@link SynthMidiRoute#setSessionListener}); the broadcasts are sent here. Only the AAudio output has an id (Android 9 and
 * newer); with OpenSL ES, or on Android 8.1, there is no id and nothing is sent.
 *
 * The player cannot see whether an equalizer app is installed or whether it reacts: it only announces. Nothing else changes.
 */
final class EqualizerSession {
    private EqualizerSession() { }

    private static boolean installed;

    /** Once per process: from now on the synth's output start, stop and restart are announced. */
    static synchronized void install(Context context) {
        if (installed) return;
        installed = true;
        final Context app = context.getApplicationContext();
        SynthMidiRoute.setSessionListener(new SynthMidiRoute.SessionListener() {
            @Override public void audioSessionChanged(int oldSession, int newSession) {
                if (oldSession > 0) send(app, AudioEffect.ACTION_CLOSE_AUDIO_EFFECT_CONTROL_SESSION, oldSession);
                if (newSession > 0) send(app, AudioEffect.ACTION_OPEN_AUDIO_EFFECT_CONTROL_SESSION, newSession);
            }
        });
    }

    private static void send(Context app, String action, int session) {
        Intent intent = new Intent(action);
        intent.putExtra(AudioEffect.EXTRA_AUDIO_SESSION, session);
        intent.putExtra(AudioEffect.EXTRA_PACKAGE_NAME, app.getPackageName());
        intent.putExtra(AudioEffect.EXTRA_CONTENT_TYPE, AudioEffect.CONTENT_TYPE_MUSIC);
        app.sendBroadcast(intent);
        android.util.Log.i("midibn-synth", (action.equals(AudioEffect.ACTION_OPEN_AUDIO_EFFECT_CONTROL_SESSION) ? "equalizer session opened: " : "equalizer session closed: ") + session);
    }
}

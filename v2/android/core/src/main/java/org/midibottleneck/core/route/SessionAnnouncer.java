package org.midibottleneck.core.route;

/**
 * Tells one listener which audio session plays (0 = none), each change once and in the order it happened. the id is read and
 * announced under one lock. Read before the lock, a close of the synth in between was announced first, and the session that had just ended
 * was announced again as open, so equalizer apps kept a session that no longer existed.
 */
final class SessionAnnouncer {
    /** Reads the id that plays now. It must not wait for another thread's {@link #announce}. */
    interface IdSource { int sessionId(); }

    private final IdSource source;
    private int announced;

    SessionAnnouncer(IdSource source) { this.source = source; }

    /** Reads the id and, when it changed, tells {@code listener} (may be null). The listener must not wait for a thread that announces. */
    synchronized void announce(SynthMidiRoute.SessionListener listener) {
        final int session = source.sessionId(), old = announced;
        if (old == session) return;
        announced = session;
        if (listener == null) return;
        try {
            listener.audioSessionChanged(old, session);
        } catch (RuntimeException ignored) {
            // an equalizer broadcast is an extra: it never stops the sound
        }
    }
}

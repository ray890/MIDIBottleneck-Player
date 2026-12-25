package org.midibottleneck.player;

import org.midibottleneck.core.route.BoundedCall;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Opens the MIDI inputs of android.media.midi off the UI thread, each Android call with a time limit.
 *
 * The bug it replaces: turning MIDI In on made the UI thread call {@code MidiDevice.openOutputPort}, a binder call into
 * the system's MIDI service; for a USB MIDI cable whose service never answered, the app froze (ANR). Now every call that
 * can hang ({@code openDevice}, {@code openOutputPort}) runs on its own thread through {@link BoundedCall}; the player
 * calls {@link #prepare} first (it returns at once) and only when {@code Done} says every input has an outcome does it
 * ask the core to turn MIDI In on. The core then calls {@link #take} on the UI thread, which only looks up the outcome
 * (a local connect on success, the stored plain sentence on failure) and never waits.
 *
 * A call that does not return in time is abandoned on its own thread; the input gets the plain sentence "The MIDI input
 * did not answer." with Details (which input, which call); an input whose earlier call is still stuck is not tried again
 * until that call returns. A late success is closed again. Plain Java (host-tested with backends that never answer).
 */
final class MidiInPrep {
    /** The Android calls; each may block or never return. */
    interface Backend {
        /** MidiManager.openDevice for the named input; null = Android did not give the device. */
        Object openDevice(String name) throws Exception;

        /** MidiDevice.openOutputPort(0); null = the port is busy. */
        Object openPort(Object device) throws Exception;

        /** Connects the receiver that delivers the bytes for {@code token}. Local, fast. */
        void connect(Object port, long token);

        /** Stops delivering. Local, fast. */
        void disconnect(Object port);

        /** Closes the port and the device; may block (called off the UI thread only). Either may be null. */
        void closeQuietly(Object device, Object port);
    }

    /** Thrown by {@link Backend#openDevice} when the backend knows the plain sentence for the failure; the message is shown as it is. */
    static final class PlainProblem extends Exception {
        PlainProblem(String sentence) { super(sentence); }
    }

    /** Called on a worker thread when every name of a {@link #prepare} has an outcome (ready or failed). */
    interface Done { void done(); }

    static final long DEFAULT_DEADLINE_MS = 3000;

    static final String DID_NOT_ANSWER = "The MIDI input did not answer.";

    private static final class Entry {
        static final int OPENING = 0, READY = 1, FAILED = 2;
        volatile int state = OPENING;
        Object device, port;
        String problem;
        long token;
        boolean connected;
        final AtomicInteger stuck = new AtomicInteger();   // calls for this input that were abandoned and still run
        String stuckWhere = "";
    }

    private final Backend backend;
    private final long deadlineMs;
    private final Object lock = new Object();
    private final Map<String, Entry> entries = new HashMap<String, Entry>();

    MidiInPrep(Backend backend, long deadlineMs) {
        this.backend = backend;
        this.deadlineMs = deadlineMs;
    }

    /** Starts opening the named inputs (those not already open) and returns at once; {@code done} may be null. */
    void prepare(List<String> names, final Done done) {
        final List<String> todo = new ArrayList<String>();
        synchronized (lock) {
            for (String n : names) {
                Entry e = entries.get(n);
                if (e != null && e.state == Entry.READY) continue;
                if (e != null && e.state == Entry.OPENING) continue;   // already on its way (the caller waits for the same outcome)
                if (e == null) { e = new Entry(); entries.put(n, e); } else { e.state = Entry.OPENING; e.problem = null; }
                todo.add(n);
            }
        }
        BoundedCall.detached("midibn-midi-in-prep", new Runnable() {
            @Override public void run() {
                for (String n : todo) openOne(n);
                if (done != null) {
                    try { done.done(); } catch (RuntimeException ignored) { }
                }
            }
        });
    }

    /** The plain-sentence outcome of one input: null = ready, else the problem, or null name unknown. Never blocks. */
    String problemOf(String name) {
        synchronized (lock) {
            Entry e = entries.get(name);
            if (e == null) return "The MIDI input \"" + name + "\" has not been opened yet.";
            if (e.state == Entry.READY) return null;
            if (e.state == Entry.OPENING) return stillOpening(name);
            return e.problem;
        }
    }

    static String stillOpening(String name) {
        return "The MIDI input \"" + name + "\" is still opening. Try again in a moment.";
    }

    /** True while any input is being opened. */
    boolean busy() {
        synchronized (lock) {
            for (Entry e : entries.values()) if (e.state == Entry.OPENING) return true;
        }
        return false;
    }

    private void openOne(final String name) {
        final Entry entry;
        synchronized (lock) { entry = entries.get(name); }
        if (entry == null) return;
        if (entry.stuck.get() > 0) {
            fail(entry, DID_NOT_ANSWER + "\n\nDetails: " + name + ": an earlier request to Android's MIDI service has still not returned"
                + (entry.stuckWhere.isEmpty() ? "" : " (stuck in: " + entry.stuckWhere + ")") + ".");
            return;
        }
        final Object[] device = new Object[1];
        final Exception[] error = new Exception[1];
        BoundedCall.Result r = BoundedCall.run("midibn-midi-in-openDevice", deadlineMs, new Runnable() {
            @Override public void run() {
                try { device[0] = backend.openDevice(name); } catch (Exception e) { error[0] = e; }
            }
        }, new Runnable() {
            @Override public void run() { entry.stuck.incrementAndGet(); }
        }, new Runnable() {
            @Override public void run() {   // came back after the caller gave up: nobody wants it any more
                entry.stuck.decrementAndGet();
                if (device[0] != null) backend.closeQuietly(device[0], null);
            }
        });
        if (!r.finished) {
            entry.stuckWhere = r.where;
            fail(entry, DID_NOT_ANSWER + "\n\nDetails: " + name + ": MidiManager.openDevice had not returned after " + deadlineMs + " ms.");
            return;
        }
        if (device[0] == null && error[0] instanceof PlainProblem) {   // the backend has its own plain sentence (direct USB input)
            fail(entry, withReason(error[0].getMessage(), name));
            return;
        }
        if (device[0] == null) {
            fail(entry, "The MIDI input \"" + name + "\" could not be opened. It may be in use by another app.\n\nDetails: Android's MIDI service did not return the device"
                + (error[0] != null ? " (" + error[0] + ")." : "."));
            return;
        }
        final Object[] port = new Object[1];
        final Exception[] portError = new Exception[1];
        r = BoundedCall.run("midibn-midi-in-openPort", deadlineMs, new Runnable() {
            @Override public void run() {
                try { port[0] = backend.openPort(device[0]); } catch (Exception e) { portError[0] = e; }
            }
        }, new Runnable() {
            @Override public void run() { entry.stuck.incrementAndGet(); }
        }, new Runnable() {
            @Override public void run() {
                entry.stuck.decrementAndGet();
                backend.closeQuietly(device[0], port[0]);
            }
        });
        if (!r.finished) {
            entry.stuckWhere = r.where;
            fail(entry, DID_NOT_ANSWER + "\n\nDetails: " + name + ": MidiDevice.openOutputPort had not returned after " + deadlineMs + " ms.");
            return;
        }
        if (port[0] == null) {
            backend.closeQuietly(device[0], null);
            fail(entry, "The MIDI input \"" + name + "\" could not be opened. It may be in use by another app.\n\nDetails: its output port is busy"
                + (portError[0] != null ? " (" + portError[0] + ")." : "."));
            return;
        }
        synchronized (lock) {
            entry.device = device[0];
            entry.port = port[0];
            entry.state = Entry.READY;
        }
    }

    /** The sentence shown when the backend gave none (the "Unable to turn on MIDI In" box had an OK button and no text). */
    static final String NO_REASON = "The MIDI input could not be opened. Nothing more was reported.";

    /** {@code sentence} when it says something, else a plain sentence with the input's name under "Details:". Never blank. */
    static String withReason(String sentence, String name) {
        if (sentence != null && !sentence.trim().isEmpty()) return sentence;
        return NO_REASON + "\n\nDetails: " + name + ": the input did not open and the system gave no reason.";
    }

    private void fail(Entry entry, String problem) {
        synchronized (lock) {
            entry.problem = problem == null || problem.trim().isEmpty() ? NO_REASON : problem;
            entry.state = Entry.FAILED;
        }
    }

    /**
     * The core asks (on the UI thread) to start delivering from the named input with {@code token}. Null = delivering;
     * else the plain sentence. Never waits: an input that was not prepared is started in the background and the answer
     * is "still opening".
     */
    String take(String name, long token) {
        Object port = null;
        boolean start = false;
        synchronized (lock) {
            Entry e = entries.get(name);
            if (e == null) {
                start = true;                     // not prepared: start now, off this thread
            } else if (e.state == Entry.FAILED) {
                return e.problem;                 // stays failed until the next prepare() tries again
            } else if (e.state == Entry.OPENING) {
                return stillOpening(name);
            } else {
                port = e.port;
                e.token = token;
                e.connected = true;
            }
        }
        if (start) {
            List<String> one = new ArrayList<String>();
            one.add(name);
            prepare(one, null);
            return stillOpening(name);
        }
        backend.connect(port, token);
        return null;
    }

    /** Stops delivering for {@code token} and closes that input (the close runs off the calling thread). */
    void release(final long token) {
        final Object device, port;
        String key = null;
        synchronized (lock) {
            for (Map.Entry<String, Entry> m : entries.entrySet()) {
                if (m.getValue().connected && m.getValue().token == token) { key = m.getKey(); break; }
            }
            if (key == null) return;
            Entry e = entries.remove(key);
            device = e.device;
            port = e.port;
        }
        try { if (port != null) backend.disconnect(port); } catch (RuntimeException ignored) { }
        BoundedCall.detached("midibn-midi-in-close", new Runnable() {
            @Override public void run() { backend.closeQuietly(device, port); }
        });
    }

    /** Closes every input (the app is going away); the close runs off the calling thread. */
    void releaseAll() {
        final List<Entry> all;
        synchronized (lock) {
            all = new ArrayList<Entry>(entries.values());
            entries.clear();
        }
        for (final Entry e : all) {
            if (e.device == null && e.port == null) continue;
            try { if (e.port != null) backend.disconnect(e.port); } catch (RuntimeException ignored) { }
            BoundedCall.detached("midibn-midi-in-close", new Runnable() {
                @Override public void run() { backend.closeQuietly(e.device, e.port); }
            });
        }
    }

    /** Forgets inputs that are open but not delivering (turned off): they are closed so the next turn-on opens afresh. */
    void releaseIdle() {
        final List<Entry> idle = new ArrayList<Entry>();
        synchronized (lock) {
            List<String> drop = new ArrayList<String>();
            for (Map.Entry<String, Entry> m : entries.entrySet()) {
                if (!m.getValue().connected && m.getValue().state != Entry.OPENING) { drop.add(m.getKey()); idle.add(m.getValue()); }
            }
            for (String k : drop) entries.remove(k);
        }
        for (final Entry e : idle) {
            if (e.device == null && e.port == null) continue;
            BoundedCall.detached("midibn-midi-in-close", new Runnable() {
                @Override public void run() { backend.closeQuietly(e.device, e.port); }
            });
        }
    }
}

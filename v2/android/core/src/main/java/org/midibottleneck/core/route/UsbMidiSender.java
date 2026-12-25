package org.midibottleneck.core.route;

import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;
import java.util.concurrent.locks.Condition;
import java.util.concurrent.locks.ReentrantLock;

/**
 * Sends MIDI bytes to a USB MIDI device: encodes them to USB-MIDI event packets ({@link UsbMidiPackets}), queues the
 * packets and sends them from a dedicated thread in bulk transfers.
 *
 * Honest timing: a bulk transfer returns when the device has taken the data, so a slow device slows the sender; when the
 * queue is full the caller of {@link #send} waits for room, and that wait is real lag, not hidden. Nothing waits for ever:
 * the bulk transfer has a timeout, the wait for room has a limit, closing waits a bounded time. When the device stops
 * accepting data (a transfer times out or fails, or no room for {@code stuckMs}) the sender is failed: {@link #send}
 * returns false at once from then on, {@link #failure()} says why in a plain sentence, and the event is reported once.
 * Nothing is dropped here: every packet accepted by {@link #send} is either sent or reported as a failure.
 *
 * How the packets are grouped into transfers is the live {@link UsbSendMode} (read before every transfer):
 * HONEST = one packet per transfer; ADAPTIVE = batches sized and paced by {@link UsbAdaptivePacer}; LARGE = the user's
 * numbers (packets per transfer, wait to fill, transfers in flight); CLASSIC = the first version's behaviour: every transfer
 * takes all waiting packets up to the whole endpoint packet, no waiting for company, one blocking transfer at a time. The code is in four parts: the queue (send, discard),
 * choosing the next batch ({@link #takeBatch}), the two ways out ({@link #sendSync}, {@link #sendAsync} with {@link #reapLoop}),
 * and the end (close, fail). Counters for the statistics are lock-free.
 * Plain Java (host-tested with a fake transport that blocks and a fake device speed).
 */
public final class UsbMidiSender {
    /** Called once, on the sender or the sending thread, when the device stopped working. */
    public interface Events {
        void onFailed(String message);

        /**
         * Asked on the sender thread when a transfer failed, BEFORE the failure becomes visible to the caller of
         * {@link #send}: was the device unplugged? The system's detach notice comes a little after the failed transfer, so the
         * implementation may wait up to {@code graceMs} for a sign. Returns the plain sentence ("... was unplugged ...") when it
         * was (the implementation has already told the player), or null when the device is still there (a failing cable).
         * Default: no way to tell.
         */
        default String deviceUnplugged(long graceMs) { return null; }
    }

    /** How long a failed transfer waits for a sign of an unplug before it counts as a failing cable (milliseconds). */
    public static final long UNPLUG_GRACE_MS = 500;

    private static final int MAX_FLIGHT = UsbSendMode.MAX_IN_FLIGHT;
    private static final int ADAPTIVE_MAX_PACKETS = UsbAdaptivePacer.MAX_BATCH;
    /** {@link #send} waits for room in pieces of this length, so that time in which the whole program stood still shows. */
    private static final long ROOM_WAIT_SLICE_NS = 100000000L;

    private final UsbTransport transport;
    private final int maxPackets;                      // packets in one transfer at most (endpoint packet size / 4)
    private final int timeoutMs;
    private final long stuckNs;
    private final Events events;
    private final UsbSendMode.Source modeRef;
    private final UsbMidiPackets packets;
    private final UsbAdaptivePacer pacer;
    private final byte[] queue;
    private int head, tail, size;
    private final ReentrantLock lock = new ReentrantLock();
    private final Condition notEmpty = lock.newCondition();
    private final Condition notFull = lock.newCondition();
    private final Condition drained = lock.newCondition();
    private final Condition windowChanged = lock.newCondition();
    private boolean closing, stop;
    private volatile String failure;
    private byte[] scratch = new byte[256];
    private final Thread thread;
    private final java.util.concurrent.CountDownLatch released = new java.util.concurrent.CountDownLatch(1);   // the transport (interface and connection) is released
    private Thread reaper;                              // started on first use of more than one transfer in flight
    // transfers in flight (async path), guarded by lock: a ring in the order they were submitted
    private final int[] flightBytes = new int[MAX_FLIGHT];
    private final long[] flightStart = new long[MAX_FLIGHT];
    private int flightHead, pending;
    // statistics, written by the sending/reaping thread only, read by anyone without locking
    private final AtomicLong accepted = new AtomicLong(), completed = new AtomicLong();
    private final AtomicLong transfers = new AtomicLong(), bytesSent = new AtomicLong(), maxTransferNs = new AtomicLong();   // atomic: the reaper thread and the blocking sender both add
    private volatile int lastBatch;
    private volatile boolean unpluggedFlag;
    private final AtomicLong completedTransfers = new AtomicLong();   // transfers that finished in full (the base of "messages per transfer")
    private final UsbSendStats.Meter statsMeter = new UsbSendStats.Meter();

    /**
     * @param maxTransfer bytes per bulk transfer at most (a multiple of 4; the endpoint's wMaxPacketSize)
     * @param timeoutMs   bulk transfer timeout (finite, for example 1000)
     * @param queueBytes  queue size in bytes (multiple of 4)
     * @param stuckMs     longest wait of {@link #send} for room in the queue before the device counts as stuck
     */
    public UsbMidiSender(UsbTransport transport, int cable, int maxTransfer, int timeoutMs, int queueBytes, int stuckMs, Events events) {
        this(transport, cable, maxTransfer, timeoutMs, queueBytes, stuckMs, events, (UsbSendMode.Source) null, true);
    }

    /**
     * @param mode the live sending mode (see {@link UsbSendMode}); null = always HONEST. Read before every transfer.
     */
    public UsbMidiSender(UsbTransport transport, int cable, int maxTransfer, int timeoutMs, int queueBytes, int stuckMs, Events events,
                         final AtomicReference<UsbSendMode> mode) {
        this(transport, cable, maxTransfer, timeoutMs, queueBytes, stuckMs, events, mode == null ? (UsbSendMode.Source) null : new UsbSendMode.Source() {
            @Override public UsbSendMode get() { return mode.get(); }
        }, true);
    }

    /**
     * A sender whose mode comes from a live source (for example {@link UsbSendChoice#sourceFor}: the choice of the group the
     * device belongs to); null = always HONEST. Read before every transfer.
     */
    public static UsbMidiSender withSource(UsbTransport transport, int cable, int maxTransfer, int timeoutMs, int queueBytes, int stuckMs,
                                           Events events, UsbSendMode.Source mode) {
        return new UsbMidiSender(transport, cable, maxTransfer, timeoutMs, queueBytes, stuckMs, events, mode, true);
    }

    private UsbMidiSender(UsbTransport transport, int cable, int maxTransfer, int timeoutMs, int queueBytes, int stuckMs, Events events,
                          UsbSendMode.Source mode, boolean sourceVariant) {
        this.modeRef = mode;
        this.transport = transport;
        int maxBytes = Math.max(4, maxTransfer & ~3);
        this.maxPackets = maxBytes / 4;
        this.timeoutMs = timeoutMs;
        this.stuckNs = stuckMs * 1000000L;
        this.events = events;
        this.packets = new UsbMidiPackets(cable);
        this.pacer = new UsbAdaptivePacer(Math.min(maxPackets, ADAPTIVE_MAX_PACKETS));
        this.queue = new byte[Math.max(maxBytes, queueBytes & ~3)];
        this.thread = new Thread(new Runnable() {
            @Override public void run() { loop(); }
        }, "midibn-usb-send");
        this.thread.setDaemon(true);
        this.thread.start();
    }

    // ----------------------------------------------------------------------------- statistics (no locks)

    public boolean isFailed() { return failure != null; }

    /** Plain sentence for the failure, or null. */
    public String failure() { return failure; }

    /** Bulk transfers completed (or tried). */
    public long transfers() { return transfers.get(); }

    public long bytesSent() { return bytesSent.get(); }

    public long malformed() { return packets.malformed(); }

    /** Longest single transfer so far, in nanoseconds (time from the start of the transfer to its completion). */
    public long maxTransferNs() { return maxTransferNs.get(); }

    /** Messages (USB-MIDI packets) accepted by {@link #send} so far. */
    public long packetsAccepted() { return accepted.get(); }

    /** Messages (USB-MIDI packets) the device has actually taken (their transfer completed). Cheap; no locking. */
    public long packetsCompleted() { return completed.get(); }

    /** Messages accepted but not yet taken by the device (the lag in messages). */
    public long packetsWaiting() { return Math.max(0, accepted.get() - completed.get()); }

    /** The most packets one transfer can carry on this device (the endpoint's packet size / 4). */
    public int maxPacketsPerTransfer() { return maxPackets; }

    /** Packets in the last transfer started. */
    public int lastBatchPackets() { return lastBatch; }

    /** ADAPTIVE: the honest rate measured so far in messages per second (0 = not yet), and the size now used. */
    public double adaptiveHonestRate() { return pacer.honestRate(); }

    public int adaptiveBatch() { return pacer.batch(); }

    /** Transfers that finished in full. */
    public long completedTransfers() { return completedTransfers.get(); }

    /**
     * The "Messages per transfer" figure (real counts of finished transfers: the last second or two and since opening). Call
     * from one thread (the screen's refresh) or under your own lock; it keeps its own window.
     */
    public synchronized UsbSendStats sendStats() {
        return statsMeter.update(System.nanoTime(), completedTransfers.get(), completed.get()).withCapacity(maxPackets);
    }

    // ----------------------------------------------------------------------------- part 1: the queue

    /** Queues bytes for the device. False when the sender has failed (the reason is {@link #failure()}). One thread at a time. */
    public boolean send(byte[] data, int offset, int length) {
        if (failure != null) return false;
        if (length <= 0) return true;
        int need = UsbMidiPackets.maxOutput(length);
        if (scratch.length < need) scratch = new byte[need];
        int n = packets.encode(data, offset, length, scratch, 0);
        int done = 0;
        // Time without room that counts against the device. Not the time our own program stood still (frozen, swapped out, a long
        // pause): the device cannot be blamed for it, and it may have room the moment the sender thread runs again.
        long waited = 0, seen = System.nanoTime();
        lock.lock();
        try {
            while (done < n) {
                if (failure != null || closing) return false;
                int room = queue.length - size;
                if (room < 4) {
                    long now = System.nanoTime();
                    long gap = now - seen;
                    seen = now;
                    if (gap > 2 * ROOM_WAIT_SLICE_NS) {      // a piece took far longer than asked: we were not running
                        waited = Math.max(0, Math.min(waited, stuckNs - 2 * ROOM_WAIT_SLICE_NS));   // at least 0.2 s more for the sender to run
                    } else {
                        waited += gap;
                    }
                    if (waited >= stuckNs) {
                        fail("The USB MIDI device stopped accepting data. Check the cable, or unplug it and plug it in again.",
                            "no room in the send queue for " + (stuckNs / 1000000L) + " ms; " + size + " bytes waiting");
                        return false;
                    }
                    try {
                        notFull.awaitNanos(Math.min(ROOM_WAIT_SLICE_NS, stuckNs - waited));
                    } catch (InterruptedException e) {
                        Thread.currentThread().interrupt();
                        return false;
                    }
                    continue;
                }
                int chunk = Math.min(n - done, room & ~3);
                for (int i = 0; i < chunk; i++) {
                    queue[tail] = scratch[done + i];
                    tail = (tail + 1) % queue.length;
                }
                size += chunk;
                done += chunk;
                accepted.addAndGet(chunk / 4);
                waited = 0;                              // progress: the limit restarts
                seen = System.nanoTime();
                notEmpty.signal();
            }
            return true;
        } finally {
            lock.unlock();
        }
    }

    /**
     * The core's reset: drops queued packets and the unfinished message. Dropped packets are taken off the accepted count,
     * so the waiting count stays right (a reset is the player's own decision, not a loss).
     */
    public void discardPending() {
        lock.lock();
        try {
            accepted.addAndGet(-(size / 4));
            head = tail = size = 0;
            packets.reset();
            notFull.signalAll();
        } finally {
            lock.unlock();
        }
    }

    // ----------------------------------------------------------------------------- part 2: the next batch

    private UsbSendMode mode() {
        UsbSendMode m = modeRef == null ? null : modeRef.get();
        return m == null ? UsbSendMode.HONEST_MODE : m;
    }

    /** Transfers in flight the mode asks for, as far as the transport can do them. */
    private int flightLimit(UsbSendMode m) {
        if (m.kind != UsbSendMode.LARGE || m.inFlight <= 1) return 1;
        return Math.max(1, Math.min(Math.min(m.inFlight, MAX_FLIGHT), transport.maxInFlight()));
    }

    /**
     * Waits for packets, then for the mode's rules (the pace of ADAPTIVE, the fill time of LARGE), and moves the next batch
     * into {@code dst}. Returns the bytes (a multiple of 4), or 0 when the sender is stopped or failed. {@code info[0]} is 1
     * when more packets were still waiting (the device, not the player, set the pace of this transfer), {@code info[1]} the
     * mode kind used. Sender thread only.
     */
    private int takeBatch(byte[] dst, int[] info) {
        long fillDeadline = 0;
        lock.lock();
        try {
            while (true) {
                while (size == 0 && !stop && failure == null) {
                    fillDeadline = 0;
                    drained.signalAll();
                    notEmpty.awaitUninterruptibly();
                }
                if (size == 0 || failure != null) return 0;
                UsbSendMode m = mode();
                int target;
                long now = System.nanoTime();
                if (m.kind == UsbSendMode.ADAPTIVE) {
                    long notBefore = pacer.notBefore();
                    if (notBefore > now && !stop) {                 // paced: the queue keeps filling meanwhile
                        notEmpty.awaitNanos(notBefore - now);
                        continue;
                    }
                    target = pacer.batch();
                } else if (m.kind == UsbSendMode.LARGE) {
                    target = Math.min(m.perTransfer, maxPackets);
                    if (m.waitMs > 0 && size < target * 4 && !stop && !closing) {   // wait a little for the transfer to fill
                        if (fillDeadline == 0) fillDeadline = now + m.waitMs * 1000000L;
                        if (now < fillDeadline) {
                            notEmpty.awaitNanos(fillDeadline - now);
                            continue;
                        }
                    }
                } else if (m.kind == UsbSendMode.CLASSIC) {
                    target = maxPackets;                    // whatever is waiting, up to the whole endpoint packet; no wait
                } else {
                    target = 1;
                }
                int len = Math.min(size, Math.max(1, target) * 4) & ~3;
                for (int i = 0; i < len; i++) {
                    dst[i] = queue[head];
                    head = (head + 1) % queue.length;
                }
                size -= len;
                info[0] = size > 0 ? 1 : 0;
                info[1] = m.kind;
                notFull.signalAll();
                return len;
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return 0;
        } finally {
            lock.unlock();
        }
    }

    private void loop() {
        byte[] buf = new byte[maxPackets * 4];
        int[] info = new int[2];
        while (true) {
            int len = takeBatch(buf, info);
            if (len == 0) return;
            lastBatch = len / 4;
            UsbSendMode m = mode();
            int limit = flightLimit(m);
            boolean ok = limit > 1 ? sendAsync(buf, len, limit) : sendSync(buf, len, info[0] != 0, info[1] == UsbSendMode.ADAPTIVE);
            if (!ok) return;
        }
    }

    // ----------------------------------------------------------------------------- part 3a: one blocking transfer

    private boolean sendSync(byte[] buf, int len, boolean saturated, boolean adaptive) {
        if (!awaitNoneInFlight()) return false;
        int sent = 0;
        long first = System.nanoTime();
        if (adaptive) pacer.onStart(first, len / 4);
        while (sent < len) {
            long t0 = System.nanoTime();
            int r = transport.bulkOut(buf, sent, len - sent, timeoutMs);
            long dur = System.nanoTime() - t0;
            transfers.incrementAndGet();
            maxTransferNs.accumulateAndGet(dur, Math::max);
            if (RouteTrace.on) RouteTrace.record(RouteTrace.ROUTE_USB, t0, dur, len - sent, r);
            if (r > 0) {
                sent += r;
                bytesSent.addAndGet(r);
                continue;
            }
            failTransfer(len - sent, r, dur);
            return false;
        }
        completedTransfers.incrementAndGet();
        completed.addAndGet(len / 4);
        if (adaptive) pacer.onDone(len / 4, System.nanoTime() - first, saturated);
        return true;
    }

    private boolean awaitNoneInFlight() {
        lock.lock();
        try {
            while (pending > 0 && failure == null) windowChanged.awaitUninterruptibly();
            return failure == null;
        } finally {
            lock.unlock();
        }
    }

    // ----------------------------------------------------------------------------- part 3b: several transfers in flight

    private boolean sendAsync(byte[] buf, int len, int limit) {
        lock.lock();
        try {
            if (reaper == null) {
                reaper = new Thread(new Runnable() {
                    @Override public void run() { reapLoop(); }
                }, "midibn-usb-reap");
                reaper.setDaemon(true);
                reaper.start();
            }
            while (pending >= limit && failure == null) windowChanged.awaitUninterruptibly();   // the window is full: wait (real lag)
            if (failure != null) return false;
        } finally {
            lock.unlock();
        }
        long t0 = System.nanoTime();
        if (!transport.submit(buf, 0, len)) {
            failTransfer(len, -1, System.nanoTime() - t0);
            return false;
        }
        lock.lock();
        try {
            int slot = (flightHead + pending) % MAX_FLIGHT;
            flightBytes[slot] = len;
            flightStart[slot] = t0;
            pending++;
            windowChanged.signalAll();
        } finally {
            lock.unlock();
        }
        return true;
    }

    /** Waits for the oldest transfer in flight, again and again. Reaper thread only. */
    private void reapLoop() {
        while (true) {
            lock.lock();
            try {
                while (pending == 0 && !stop && failure == null) windowChanged.awaitUninterruptibly();
                if (failure != null || pending == 0) return;
            } finally {
                lock.unlock();
            }
            long t0 = System.nanoTime();
            int r = transport.awaitOne(timeoutMs);
            long end = System.nanoTime();
            int len;
            long start;
            lock.lock();
            try {
                if (pending == 0) continue;                  // discarded by a failure meanwhile
                len = flightBytes[flightHead];
                start = flightStart[flightHead];
                flightHead = (flightHead + 1) % MAX_FLIGHT;
                pending--;
                windowChanged.signalAll();
                if (pending == 0) drained.signalAll();
            } finally {
                lock.unlock();
            }
            transfers.incrementAndGet();
            long dur = end - start;
            maxTransferNs.accumulateAndGet(dur, Math::max);
            if (RouteTrace.on) RouteTrace.record(RouteTrace.ROUTE_USB, start, dur, len, r);
            if (r != len) {
                failTransfer(len, r, end - t0);
                return;
            }
            bytesSent.addAndGet(r);
            completedTransfers.incrementAndGet();
            completed.addAndGet(len / 4);
        }
    }

    // ----------------------------------------------------------------------------- part 4: the end

    private void failTransfer(int bytes, int result, long durNs) {
        boolean timedOut = durNs >= timeoutMs * 1000000L * 9 / 10;
        String details = "a bulk transfer of " + bytes + " bytes returned " + result + " after " + (durNs / 1000000L) + " ms (limit "
            + timeoutMs + " ms)";
        // The failed transfer arrives before Android's detach notice: ask first (this thread waits, the caller of send() keeps
        // filling the queue), so a real unplug is known before anything reports an error. A timeout waited long enough already.
        String unplugged = null;
        if (events != null) {
            try { unplugged = events.deviceUnplugged(timedOut ? 0 : UNPLUG_GRACE_MS); } catch (RuntimeException ignored) { }
        }
        if (unplugged != null) {
            unpluggedFlag = true;
            fail(unplugged, details);
            return;
        }
        fail(timedOut ? "The USB MIDI device stopped accepting data. Check the cable, or unplug it and plug it in again."
                      : events == null ? "The USB MIDI device did not accept the data. It may have been unplugged. Choose the output again."
                      : "The USB MIDI device did not accept the data. It is still connected: check the cable, or unplug it and plug it in again.",
            details);
    }

    /** True when the failure was an unplug confirmed by {@link Events#deviceUnplugged} (not a failing cable). */
    public boolean wasUnplugged() { return unpluggedFlag; }

    /**
     * Lets the queue drain for at most {@code drainMs} (so the last messages, such as the panic, reach the device), stops
     * the sender thread and releases the transport on a detached thread. Returns after at most about
     * {@code drainMs} plus a short join; never waits for a stuck transfer.
     */
    public void close(long drainMs) {
        lock.lock();
        try {
            closing = true;
            long left = drainMs * 1000000L;
            while ((size > 0 || pending > 0) && failure == null && left > 0) {
                try {
                    left = drained.awaitNanos(left);
                } catch (InterruptedException e) {
                    Thread.currentThread().interrupt();
                    break;
                }
            }
            stop = true;
            notEmpty.signalAll();
            notFull.signalAll();
            windowChanged.signalAll();
        } finally {
            lock.unlock();
        }
        try {
            thread.join(150);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        final Thread reap = reaper;
        // The transport is released after the sender thread has ended (a transfer in progress ends by its timeout), never here.
        BoundedCall.detached("midibn-usb-release", new Runnable() {
            @Override public void run() {
                try {
                    thread.join(timeoutMs * 3L + 1000L);
                    if (reap != null) reap.join(timeoutMs * 3L + 1000L);
                } catch (InterruptedException ignored) { }
                try { transport.close(); } catch (RuntimeException ignored) { }
                released.countDown();
            }
        });
    }

    /**
     * After {@link #close}: waits up to {@code ms} for the interface to be released and the connection closed
     * (releaseInterface + close, done on the release thread). True when it is released. Used before a service port of the
     * same USB device is opened: the two must never be open at once.
     */
    public boolean awaitReleased(long ms) {
        try {
            return released.await(ms, java.util.concurrent.TimeUnit.MILLISECONDS);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
    }

    private void fail(String sentence, String details) {
        boolean first;
        lock.lock();
        try {
            first = failure == null;
            if (first) failure = sentence + "\n\nDetails: " + details;
            head = tail = size = 0;
            pending = 0;
            notFull.signalAll();
            notEmpty.signalAll();
            drained.signalAll();
            windowChanged.signalAll();
        } finally {
            lock.unlock();
        }
        if (first && events != null) {
            try { events.onFailed(failure); } catch (RuntimeException ignored) { }
        }
    }
}

package org.midibottleneck.player;

/**
 * The output that was unplugged and may come back. While the player carries on on None it
 * remembers who the device was ({@link Waiting}); when a device with the same identity is listed again it becomes the output
 * by itself, playing, paused or stopped. A direct USB device that Android must allow again after the replug is asked for
 * once per replug. The waiting is NOT ended by Stop or by the end of the song; it ends when the device is taken back, with
 * any pick of the user, when another output becomes selected, and with the app process.
 *
 * Identity = route kind (direct USB or Android's MIDI service) + the device name + the hardware identity when the route
 * can read it ("vendor:product:serial" for USB). Two identical cables with different serial numbers are told apart; a
 * serial the app was not allowed to read (before the permission) does not count against the match. Plain Java (host-tested).
 */
final class OutputReturn {
    final boolean directUsb;
    final String name;
    final String hardware;   // "" = not known

    OutputReturn(boolean directUsb, String name, String hardware) {
        this.directUsb = directUsb;
        this.name = name == null ? "" : name;
        this.hardware = hardware == null ? "" : hardware;
    }

    /** True when the listed device (this route kind, this name, this hardware identity) is the remembered one. */
    boolean matches(boolean otherDirectUsb, String otherName, String otherHardware) {
        if (directUsb != otherDirectUsb || otherName == null || !name.equals(otherName)) return false;
        return hardwareMatches(hardware, otherHardware == null ? "" : otherHardware);
    }

    /** Vendor and product must agree when both are known; the serial only when both sides could read one. */
    static boolean hardwareMatches(String a, String b) {
        if (a.isEmpty() || b.isEmpty()) return true;
        String[] x = a.split(":", -1);
        String[] y = b.split(":", -1);
        if (x.length < 2 || y.length < 2) return a.equals(b);
        if (!x[0].equals(y[0]) || !x[1].equals(y[1])) return false;
        String sx = x.length > 2 ? x[2] : "";
        String sy = y.length > 2 ? y[2] : "";
        return sx.isEmpty() || sy.isEmpty() || sx.equals(sy);
    }

    /**
     * The position (1-based in the output list, counted like {@link RouteCatalog#resolve}) of the listed hardware device that
     * is the remembered one, or -1.
     */
    static int find(RouteCatalog catalog, OutputReturn wanted) {
        if (wanted == null) return -1;
        for (int p = 1; ; p++) {
            RouteCatalog.Target t = catalog.resolve(p);
            if (t == null) return -1;
            if (!t.hardware) continue;
            if (wanted.matches(catalog.isDirectUsb(t.route), t.name, catalog.identityOf(t))) return p;
        }
    }

    /** What to remember about the device at {@code target}, or null for None and for a device that is not hardware. */
    static OutputReturn of(RouteCatalog catalog, RouteCatalog.Target target) {
        if (target == null || !target.hardware) return null;
        return new OutputReturn(catalog.isDirectUsb(target.route), target.name, catalog.identityOf(target));
    }

    /** The short note after the user refused the box the player raised by itself for a returning device (the red entry stays). */
    static String deniedNote(String name) {
        return name + " was not allowed - choose it in the Output list to be asked again";
    }

    /**
     * the waiting for an unplugged output (the red "(unplugged)" entry is shown while {@link #awaited} is set).
     * Plain Java (host-tested); PlayerHost feeds it the events and acts on the {@link Step} it returns.
     */
    static final class Waiting {
        /** What the player does after a look at the device list. */
        enum Step {
            NOTHING,      // not waiting, the device is not listed, or Android's box was already asked for since this replug
            ENDED,        // another output is selected: the waiting is over (nothing is taken back)
            TAKE_BACK,    // the device is listed and usable: make it the output
            ASK           // the device is listed but Android must allow it first: ask once (Allow takes it back)
        }

        private OutputReturn awaited;
        private boolean askedThisReplug;

        /** The device waited for, or null. */
        OutputReturn awaited() { return awaited; }

        /** The selected output was unplugged ({@code who} = its identity, read while it was listed; null = not a hardware device). */
        void unplugged(OutputReturn who) {
            if (who == null) return;   // the built-in synth or the companion is never waited for
            awaited = who;
            askedThisReplug = false;
        }

        /** The user picked an output (any entry, None too): the device is no longer waited for. */
        void userPicked() { end(); }

        /** The device was taken back (or another output became selected). */
        void end() {
            awaited = null;
            askedThisReplug = false;
        }

        /**
         * A look at the device list: {@code listed} = the awaited device is listed now, {@code selectionNone} = the output is
         * None, {@code needsPermission} = Android must allow the listed device first. Stop, pause and the end of the song do
         * not matter here: the same answer in every state.
         */
        Step onList(boolean listed, boolean selectionNone, boolean needsPermission) {
            if (awaited == null) return Step.NOTHING;
            if (!selectionNone) { end(); return Step.ENDED; }
            if (!listed) { askedThisReplug = false; return Step.NOTHING; }   // gone (again): the next replug may ask once more
            if (!needsPermission) return Step.TAKE_BACK;
            if (askedThisReplug) return Step.NOTHING;                         // after a Deny: not again until the next replug
            askedThisReplug = true;
            return Step.ASK;
        }
    }
}

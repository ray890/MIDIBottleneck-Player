package org.midibottleneck.player;

import org.midibottleneck.core.route.BluetoothMidiPlan;

/**
 * the decisions of three screen-lifecycle fixes, kept free of Android classes so
 * host tests can run them without a phone. The screens call these and only do the drawing.
 */
final class DialogGuards {
    private DialogGuards() {}

    /** A choice dialog (ChoiceSpinner) and the list it was opened on: a replaced list closes it, a tap on a stale list does nothing. */
    static final class ListGuard {
        private Object shownOn;

        /** The dialog opened on {@code adapter}. */
        void opened(Object adapter) { shownOn = adapter; }

        /** The dialog closed (any way). */
        void closed() { shownOn = null; }

        /** The spinner is given {@code next}: true when an open dialog must close because its rows no longer match. */
        boolean closeOnReplace(boolean dialogShowing, Object current, Object next) { return dialogShowing && next != current; }

        /** A row was tapped while the spinner holds {@code current}: true when the tap still means that position. */
        boolean tapApplies(Object current) { return shownOn != null && shownOn == current; }
    }

    /** The Track routing "could not be applied" box: its text is saved with the screen and shown again after a rotation. */
    static final class ErrorMemory {
        private String pending;

        /** The box is on screen with {@code text}. */
        void shown(String text) { pending = text; }

        /** What to put into the saved state, or null when no box is on screen. */
        String toSave() { return pending; }

        /** At create: true when a saved box must be shown again instead of building the normal page. */
        static boolean showAgain(String saved) { return saved != null; }
    }

    /** What the screen does after Android's Bluetooth picker answers. */
    interface PickSink {
        void nothingChosen();
        void connect(String address, String name, boolean forOutput);
    }

    /** The address as the player keeps it (upper case, colons), or null when it is not a usable Bluetooth address. */
    static String usableAddress(String address) {
        if (address == null || BluetoothMidiPlan.identity(address).isEmpty()) return null;
        return address.toUpperCase(java.util.Locale.ROOT);
    }

    /** A pick's answer ({@code address} null or unusable = Cancel or nothing readable): the hint, or a connect for the list that asked. */
    static void deliverPick(String address, String name, boolean forOutput, PickSink sink) {
        String a = usableAddress(address);
        if (a == null) sink.nothingChosen();
        else sink.connect(a, name == null ? "" : name, forOutput);
    }
}

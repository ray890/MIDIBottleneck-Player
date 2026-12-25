package org.midibottleneck.player;

/**
 * The six menu toggles of the main screen (Apply queue limit without slowdown, Queue age limit, state chase, ...) and what
 * is remembered of them, as plain logic without Android classes (so a plain-Java test can run it). {@link Remembered} lends
 * it the player core through {@link Core}.
 *
 * Some toggles switch another one off by themselves ("Queue age limit" and "Apply queue limit without slowdown" exclude each
 * other; the rate model "None" switches "Apply queue limit" off), so after every change the state of ALL six, as the core
 * reports it, is stored, and not only the one that was tapped. A remembered value that has not been put back yet
 * is kept as it is until it has been.
 */
final class RememberedToggles {
    /** What the player core offers; every call reads the core as it is now. */
    interface Core {
        boolean checked(int which);
        boolean enabled(int which);
        void flip(int which);
        /** Reads the core's state again (the state read by {@link #checked} and {@link #enabled} is only current after this). */
        void refresh();
    }

    static final int COUNT = PagesModel.TOGGLES;
    private final Prefs prefs;
    private final Boolean[] pending = new Boolean[COUNT];   // null = nothing to do

    RememberedToggles(Prefs prefs) {
        this.prefs = prefs;
        for (int i = 0; i < COUNT; i++) pending[i] = prefs.getBool(Prefs.MENU_TOGGLE + i);
    }

    /** True while a remembered value is waiting to be applied. */
    boolean pending() {
        for (Boolean t : pending) if (t != null) return true;
        return false;
    }

    /** Puts back what can be put back now (a toggle is applied once it is enabled); true when it changed the core. */
    boolean step(Core core) {
        boolean changed = false, applied = false;
        for (int i = 0; i < COUNT; i++) {
            Boolean want = pending[i];
            if (want == null || !core.enabled(i)) continue;
            pending[i] = null;
            applied = true;
            if (core.checked(i) != want) {
                core.flip(i);
                core.refresh();      // the flip may have switched another toggle by itself: the next one is judged on the new state
                changed = true;
            }
        }
        if (applied && !pending()) storeAll(core);   // what the core ended up with, in case the order of the flips mattered
        return changed;
    }

    /** The user flipped toggle {@code which}: flips it in the core, redraws, and remembers all six states as the core now reports them. */
    void userToggled(Core core, int which) {
        boolean[] before = new boolean[COUNT];
        for (int i = 0; i < COUNT; i++) before[i] = core.checked(i);
        core.flip(which);
        core.refresh();
        pending[which] = null;
        // A toggle the core switched by itself has lost its remembered value too (it must not come back at the next step).
        for (int i = 0; i < COUNT; i++) if (i != which && core.checked(i) != before[i]) pending[i] = null;
        storeAll(core);
    }

    /** Remembers all six states as the core reports them now (a choice elsewhere, such as the rate model, may have changed some). */
    void storeAll(Core core) {
        for (int i = 0; i < COUNT; i++) {
            if (pending[i] != null) continue;     // still waiting to be put back: its stored value stays
            prefs.putBool(Prefs.MENU_TOGGLE + i, core.checked(i));
        }
    }
}

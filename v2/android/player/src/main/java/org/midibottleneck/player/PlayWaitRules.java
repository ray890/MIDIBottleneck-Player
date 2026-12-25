package org.midibottleneck.player;

/**
 * What the player does with a Play that waits for an output to open, when the output opener reports that open finished
 * Apart from Android so it can be host-tested.
 */
final class PlayWaitRules {
    private PlayWaitRules() { }

    enum Step {
        /** Nothing to do for the Play wait (the open was for another device), only redraw. */
        NONE,
        /** The device opened: stop waiting and start playing (if the selection still is this device). */
        START,
        /** Keep waiting: Android's permission answer opens the device again. */
        KEEP_WAITING,
        /** Stop waiting and show the problem. */
        CLEAR_WITH_NOTICE,
        /** Stop waiting quietly (the open was cancelled because the user chose something else). */
        CLEAR
    }

    /**
     * @param playTarget the device Play waits for, or null
     * @param target     the device whose open finished
     * @param stillWanted true when the user has not picked anything else since (the output was only busy, not given up)
     * @param problem    null when open, else the message (including the catalog's "not wanted" and "permission pending" texts)
     */
    static Step onOpenFinished(RouteCatalog.Target playTarget, RouteCatalog.Target target, String problem, boolean stillWanted) {
        if (playTarget == null || !OutputOpener.sameDevice(playTarget, target)) return Step.NONE;
        if (RouteCatalog.NOT_WANTED.equals(problem)) return stillWanted ? Step.CLEAR_WITH_NOTICE : Step.CLEAR;   // selection moved: quiet; still wanted (output busy): say so
        if (problem == null) return Step.START;
        if (problem.equals(RouteCatalog.PERMISSION_PENDING)) return Step.KEEP_WAITING;
        return Step.CLEAR_WITH_NOTICE;
    }
}

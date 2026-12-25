package org.midibottleneck.player;

/**
 * what a failed soundfont load means for the soundfont's entry in the recent list. A file that did not load
 * because memory was short is fine and stays (memory may be free next time); the message is then the reason itself. Any
 * other failure takes the entry out, as before.
 */
final class LoadFailure {
    private LoadFailure() { }

    static boolean wasMemory(String problem) {
        // DlsBank::kNoMemory (with or without what became of the earlier bank after it), and DlsLoader's own sentence
        return problem != null && (problem.startsWith("There is not enough free memory to load this sound bank")
            || problem.startsWith("This sound bank is too large to load on this phone."));
    }

    static boolean leavesList(String problem) { return problem != null && !wasMemory(problem); }

    /** At app start: whether the choice of last time is given up (a soundfont that only did not fit is kept and tried again). */
    static boolean forgetsChoice(String problem) { return problem != null && !wasMemory(problem); }

    static String startNotice(String name, String problem) {
        if (wasMemory(problem)) return "The sound bank used last time (" + name + ") was not loaded; the built-in sounds are used. "
            + problem + " It is tried again the next time the app starts.";
        return "The sound bank used last time (" + name + ") could not be opened; the built-in sounds are used.";
    }

    /**
     * What the Sonivox tab shows after a load: the failure, or else the note about a soundfont loaded only in part. When the new one
     * failed and the earlier one was loaded again, that earlier one may now be only in part, so its note follows the failure.
     */
    static String shown(String problem, String partial) {
        if (problem == null) return partial != null ? partial : "";
        if (partial != null && problem.endsWith("The sound bank used before was loaded again.")) return problem + " " + partial;
        return problem;
    }

    static String removedNotice(String name, String problem) {
        return "\"" + name + "\" could not be opened and was removed from the list. " + problem;
    }
}

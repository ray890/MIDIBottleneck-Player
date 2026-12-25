package org.midibottleneck.player;

import org.midibottleneck.words.UiWords;

import java.util.ArrayList;
import java.util.List;

/**
 * What the synth tab shows below its level meter, as plain data (no Android classes; host-tested): groups of rows of boxes,
 * a strip of alerts, and a compact "details" list. One model per refresh; the view is built once from the first one and
 * every later one only changes texts and colours (the ids and the shape of a model never change for one kind of synth).
 *
 * A {@link Cell} is a box: a caption over a value. Its {@link Cell#kind} says how it looks and acts:
 * <ul>
 * <li>{@link #STAT}: a figure the synth reports (the look of the Live tab's statistics);</li>
 * <li>{@link #NUMBER}: a number the user can set, in the colours of the bottom buttons; a tap types, a sideways drag scrubs;</li>
 * <li>{@link #CHOICE}: one of a short list, in the same colours; a tap opens the list.</li>
 * </ul>
 * A cell with {@link Cell#slot} set is a place kept for a figure or a setting the synth does not report or accept yet; it
 * says "not reported" and is never filled with an invented value.
 */
final class SynthTabModel {
    static final int STAT = 0, NUMBER = 1, CHOICE = 2;
    static final String NOT_REPORTED = "not reported";
    static final String NONE = "--";

    /** a greyed box is deliberately unusable until it is enabled again: it ignores touches (a number box being typed in keeps working). */
    static boolean ignoresTouch(boolean dim, boolean typing) { return dim && !typing; }

    static final class Cell {
        final String id, caption;
        final int kind;
        String value = NONE;
        boolean problem;      // a value that means something went wrong: warning colour with a frame
        boolean extreme;      // an editable value set to something extreme: its text is orange (see ExtremeValues); nothing else changes
        boolean held;         // the player is being held now (tinted box; a response, not a problem)
        String line2 = "";    // a second line inside the box, under the value ("Send limit used 73 %"); empty = none
        boolean big;          // the prominent boxes (rendering time)
        boolean wide;         // takes a whole row (a detail)
        /** every value this box can show, now or while a song plays; a row whose boxes all say so keeps its layout whatever they show ({@link FairShare#steady}); null = not said. */
        String[] mayShow;
        boolean slot;         // a place kept for something not reported / not settable yet
        boolean dim;          // an editable box that has no effect right now (reverb amount while reverb is off)
        String longest = "";  // editable boxes: the longest value, so the box is only as wide as that
        /** small grey words under the name of an editable box: why it is greyed ("Used only by Wait") or "restarts sound"; empty = none. */
        String note = "";
        long number, min, max;
        String[] choices;
        int choice;
        /** W4: a choice box with a tick box to its left (the Wait limit: unticked = no limit). */
        boolean tick, ticked = true;
        /** a box that is only a tick box (with {@link #tick}): a tap anywhere on it ticks or unticks it, no list
         *  opens, and the value says "On" or "Off" ("Keep each audio block on time"). */
        boolean checkOnly;
        /** What a screen reader says for a tick-only box whose short caption needs its neighbour ("Automatic" beside Sound buffer); empty = the caption. */
        String spoken = "";
        /** a page box shown only when it matters (Slowest block over 100 %, Overload relief while working, Errors above 0); its figure is always in the details. */
        boolean hidden;
        /** a details copy of a figure the page shows by itself when it is a problem: red here too, but not counted on the Show details button twice. */
        boolean onPage;

        /** P16: the description behind the box's help button: a one-line plain summary first, then short blocks ("\n\n"). */
        String help = "";
        /** P16: editable boxes: the starting value the box's reset button restores (-1 = no reset button). */
        long resetNumber = -1;
        int resetChoice = -1;

        Cell(String id, String caption, int kind) { this.id = id; this.caption = caption; this.kind = kind; }
        Cell help(String h) { help = h == null ? "" : h; return this; }
        Cell value(String v) { value = v; return this; }
        Cell problem(boolean p) { problem = p; return this; }
        Cell extreme(boolean e) { extreme = e; return this; }
        Cell held(boolean h) { held = h; return this; }
        Cell note(String t) { note = t == null ? "" : t; return this; }
        Cell line2(String t) { line2 = t == null ? "" : t; return this; }
        Cell big() { big = true; return this; }
        Cell wide() { wide = true; return this; }
        Cell mayShow(String... all) { mayShow = all; return this; }
        Cell slot() { slot = true; value = NOT_REPORTED; return this; }
        Cell hidden(boolean h) { hidden = h; return this; }
        Cell onPage(boolean p) { onPage = p; return this; }
    }

    /**
     * (decision 11): one part of the details, under a heading. The parts follow the page's groups in the page's order, then
     * MIDI In and About the synth ({@link #PART_ORDER}); each holds one figure per line. A part starts folded unless it holds a
     * figure to check.
     */
    static final class Part {
        final String title;
        final List<Cell> cells = new ArrayList<Cell>();
        Part(String title) { this.title = title; }
        boolean hasProblem() { for (Cell c : cells) if (c.problem) return true; return false; }
        int problems() { int n = 0; for (Cell c : cells) if (c.problem && !c.onPage) n++; return n; }
    }

    static final String PART_MIDI_IN = "MIDI IN", PART_ABOUT = "ABOUT THE SYNTH";
    /** The order of the details' parts: the page's groups, then MIDI In and About the synth. */
    /** The heading a details part shows (handoff question 3, 11-20): the NOT PLAYED part lists the parts that add up to the queue total; the page group keeps its name. */
    static String partShown(String title) { return UiWords.GROUP_NOT_PLAYED.equals(title) ? UiWords.GROUP_NOT_PLAYED_QUEUE_PARTS : title; }
    static final String[] PART_ORDER = { UiWords.GROUP_VOICES, UiWords.GROUP_SOUND, UiWords.GROUP_QUEUE, UiWords.GROUP_LOAD, UiWords.GROUP_EVENT_BUFFER, UiWords.GROUP_NOT_PLAYED, PART_MIDI_IN, PART_ABOUT };   // the page's groups, from the word table

    static final class Group {
        final String title;
        final List<List<Cell>> rows = new ArrayList<List<Cell>>();
        Group(String title) { this.title = title; }
        Group row(Cell... cells) {
            List<Cell> r = new ArrayList<Cell>();
            for (Cell c : cells) if (c != null) r.add(c);   // null = a figure this phone or output never gives; the others close up
            if (!r.isEmpty()) rows.add(r);
            return this;
        }
    }

    final List<Group> groups = new ArrayList<Group>();
    /** Every details cell in reading order (the parts one after another; filled by {@link #collectAlerts}). */
    final List<Cell> details = new ArrayList<Cell>();
    /** the details by part, in {@link #PART_ORDER} (parts without a cell are left out). */
    final List<Part> parts = new ArrayList<Part>();
    final List<String> alerts = new ArrayList<String>();
    /** The line under the two buttons at the top: the sound bank in use, or what the MIDIBottleneck Synth app uses. */
    String soundLine = "";
    /** (design Q4 A): BASSMIDI tab only: volume and Limiter as one read-only line under the meter ("Volume 100 % - Limiter on (set in the MIDIBottleneck Synth app)"); empty = none. */
    String volumeLine = "";
    /** A sentence for a synth that is not running or reports nothing (shown under the meter); empty when all is well. */
    String message = "";
    /** True when this model describes the BASSMIDI companion (no sound bank buttons of our own, no overload relief ...). */
    boolean bass;
    /** BASSMIDI only: the companion reports its level (version 2 figures); the meter shows these numbers (share of full scale, 1.0 = 0 dB). */
    boolean levelAvailable;
    double outLevel, preLimiter;
    /** BASSMIDI only (P16): the companion's limiter is on, and how much it turns down now (dB, 0 = not limiting). */
    boolean limiterOn;
    double limiterDb;
    long clippedBlocks;
    /** (decision 12): the figures the status line at the top of the tab is worked out from. */
    final SynthStatusLine.Reading status = new SynthStatusLine.Reading();

    /** Every cell in reading order (groups first, then details). */
    List<Cell> cells() {
        List<Cell> all = new ArrayList<Cell>();
        for (Group g : groups) for (List<Cell> r : g.rows) all.addAll(r);
        all.addAll(details);
        return all;
    }

    Cell cell(String id) {
        for (Cell c : cells()) if (c.id.equals(id)) return c;
        return null;
    }

    /**
     * The details cells that show a problem, as "caption: value" lines. P16: there is no alert box any more; the Show details
     * button counts them ("Show details (2 to check)") so a closed fold still never hides a problem.
     */
    void collectAlerts() {
        // the parts in the page's order, and the flat list in the same order
        final List<Part> sorted = new ArrayList<Part>();
        // the parts follow the page's groups in the page's own order (decision 11), then the rest of PART_ORDER
        for (Group g : groups) for (Part p : parts) if (p.title.equals(g.title) && !p.cells.isEmpty() && !sorted.contains(p)) sorted.add(p);
        for (String t : PART_ORDER) for (Part p : parts) if (!sorted.contains(p)) if (p.title.equals(t) && !p.cells.isEmpty()) sorted.add(p);
        for (Part p : parts) if (!sorted.contains(p) && !p.cells.isEmpty()) sorted.add(p);
        if (!sorted.isEmpty()) {   // (a model filled the old way, straight into the flat list, keeps it)
            parts.clear();
            parts.addAll(sorted);
            details.clear();
            for (Part p : parts) details.addAll(p.cells);
        }
        alerts.clear();
        for (Cell c : details) if (c.problem && !c.onPage) alerts.add(c.caption + ": " + c.value);
    }

    /** adds a cell to the details part {@code title} (made on first use). */
    Cell detail(String title, Cell c) {
        Part part = null;
        for (Part p : parts) if (p.title.equals(title)) part = p;
        if (part == null) { part = new Part(title); parts.add(part); }
        part.cells.add(c);
        return c;
    }

    Part part(String title) { for (Part p : parts) if (p.title.equals(title)) return p; return null; }
}

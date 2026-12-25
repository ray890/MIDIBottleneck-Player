package org.midibottleneck.words;

/** which box of a page built again is the one that was being typed in, and where the cursor stands (no Android: host-tested). */
public final class TypedPlace {
    private TypedPlace() {}

    /** The place in {@code names} (the page's number boxes in order) of the box called {@code name} that was number {@code index}; -1 when it is gone. */
    public static int find(String[] names, String name, int index) {
        if (names == null || name == null) return -1;
        if (index >= 0 && index < names.length && name.equals(names[index])) return index;
        for (int i = 0; i < names.length; i++) if (!name.isEmpty() && name.equals(names[i])) return i;
        return -1;   // another set of boxes: better nothing than the text in a wrong box
    }

    /** A cursor place inside a text of this length. */
    public static int cursor(int at, int length) { return Math.max(0, Math.min(at, length)); }
}

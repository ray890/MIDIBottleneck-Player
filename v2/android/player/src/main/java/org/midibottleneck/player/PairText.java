package org.midibottleneck.player;

/**
 * 8:12 PM rule): a box that shows two values together (the current one and its maximum or limit) always shows
 * them on two lines: the first value on line 1, the second value with its word on line 2 ("417,622" over "worst 12.8 ms"). One helper, so
 * every box words its pair the same way and no value ever has to break inside a word. Plain Java.
 */
final class PairText {
    private PairText() { }

    /** The line break between the two values. */
    static final char BREAK = '\n';

    static String two(String first, String second) { return first + BREAK + second; }
    /** "5" over "of 64". */
    static String of(String first, String second) { return two(first, "of " + second); }
    /** "5" over "/ 64". */
    static String slash(String first, String second) { return two(first, "/ " + second); }
    /** "417,622" over "worst 12.8 ms". */
    static String worst(String first, String second) { return two(first, "worst " + second); }
    /** "3 x, 1.2 ms" over "longest 0.5 ms". */
    static String longest(String first, String second) { return two(first, "longest " + second); }
    /** "42.0 %" over "limit 80 %". */
    static String limit(String first, String second) { return two(first, "limit " + second); }
}

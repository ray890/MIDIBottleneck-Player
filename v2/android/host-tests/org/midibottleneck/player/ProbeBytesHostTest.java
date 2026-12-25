package org.midibottleneck.player;

/** ProbeBytes (debug builds): hex text to MIDI bytes, and that anything malformed refuses the whole text. */
public final class ProbeBytesHostTest {
    private static int checks, failed;

    private static void check(String what, boolean ok) {
        checks++;
        if (!ok) { failed++; System.out.println("FAIL " + what); }
    }

    private static void refused(String what, String text) {
        boolean threw = false;
        try { ProbeBytes.parse(text); } catch (IllegalArgumentException e) { threw = true; }
        check("refused: " + what, threw);
    }

    private static String zeros(int bytes) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < bytes; i++) b.append("00");
        return b.toString();
    }

    public static void main(String[] args) {
        byte[][] m = ProbeBytes.parse("F07E7F0901F7,c005");
        check("two parts", m.length == 2 && m[0].length == 6 && m[1].length == 2);
        check("bytes", (m[0][0] & 0xFF) == 0xF0 && (m[0][5] & 0xFF) == 0xF7 && (m[1][0] & 0xFF) == 0xC0 && m[1][1] == 5);
        check("the longest", ProbeBytes.parse(zeros(ProbeBytes.MAX_BYTES))[0].length == ProbeBytes.MAX_BYTES);
        refused("nothing", null);
        refused("empty", "");
        refused("half a byte at the end", "F07E7F0901F7,C0050");
        refused("not hex", "C005,9G4040");
        refused("full-width digits", "\uFF10\uFF10");
        refused("sign", "+1");
        refused("spaces", "C0 05");
        refused("empty part", "C005,,C006");
        refused("comma at the end", "C005,");
        refused("one byte too many", zeros(ProbeBytes.MAX_BYTES + 1));
        refused("one byte too many in parts", zeros(ProbeBytes.MAX_BYTES) + ",00");
        System.out.println("ProbeBytesHostTest: " + (checks - failed) + " of " + checks + " checks passed");
        if (failed > 0) System.exit(1);
    }
}

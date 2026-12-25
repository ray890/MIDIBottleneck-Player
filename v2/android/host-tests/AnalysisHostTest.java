package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;

import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;

/**
 * Plain-Java test of the pure parts of the Analysis page: the drawing steps of the graph ({@link GraphOps}), the graph colours
 * ({@link GraphColors}) against each other, the touch arithmetic ({@link GraphGestures}), the report text ({@link AnalysisText}),
 * and that the constants of PlayerBridge and GraphOps are in step with the enums of player_jni.cpp (path of that file as the
 * first argument).
 */
public final class AnalysisHostTest {
    private static int failures;

    private static void check(boolean ok, String what) {
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** The names of an enum in the C++ file, in order, without the trailing count entry's value. */
    private static String[] enumNames(String cpp, String header) {
        int at = cpp.indexOf(header);
        if (at < 0) return null;
        String list = cpp.substring(cpp.indexOf('{', at) + 1, cpp.indexOf('}', at));
        java.util.ArrayList<String> names = new java.util.ArrayList<String>();
        for (String raw : list.split(",")) {
            String name = raw.trim();
            if (!name.isEmpty()) names.add(name);
        }
        return names.toArray(new String[0]);
    }

    private static int constant(Class<?> c, String name) throws Exception {
        Field f = c.getDeclaredField(name);
        f.setAccessible(true);
        return f.getInt(null);
    }

    private static void sameEnum(String cpp, String header, Class<?> c, String cppPrefix, String javaPrefix, String countName) throws Exception {
        String[] names = enumNames(cpp, header);
        check(names != null, header + " found");
        if (names == null) return;
        for (int i = 0; i < names.length; i++) {
            String name = names[i];
            String javaName = name.startsWith(cppPrefix) ? javaPrefix + name.substring(cppPrefix.length()) : name;
            try {
                check(constant(c, javaName) == i, javaName + " is " + constant(c, javaName) + " in Java, " + i + " in player_jni.cpp");
            } catch (NoSuchFieldException e) {
                check(false, javaName + " missing in " + c.getSimpleName());
            }
        }
        if (countName != null) check(constant(c, countName) == names.length - 1, countName + " is the last entry of " + header);
    }

    public static void main(String[] args) throws Exception {
        check(AnalysisText.unitLabel("Length of one step:", "ms").equals("Length of one step (ms):"), "the unit stands before the colon");
        check(AnalysisText.unitLabel("Interval", "ms").equals("Interval (ms)"), "a label without a colon gets none");
        check(AnalysisText.cancelledAdvice("Analysis calculation cancelled. To start it again, choose a Resolution.\r\n").equals("To start it again, choose a Resolution."),
            "a cancelled first calculation: the row under the Resolution list says how to go on");
        check(AnalysisText.cancelledAdvice("Analysis calculation cancelled.\r\nSong length: 1:00").isEmpty() && AnalysisText.cancelledAdvice("Song length: 1:00").isEmpty()
                && AnalysisText.cancelledAdvice(null).isEmpty(), "no advice with any other report");
        // ---- drawing steps
        int[] ops = {
            GraphOps.FILL, 0, 0, 100, 50, GraphOps.C_BACKGROUND, 255,
            GraphOps.LINE, 1, 2, 3, 4, GraphOps.C_GRID, 255, 0, 10,
            GraphOps.POLY, 5, GraphOps.C_EVENTS, 20, 3, 10, 12, 8,
            GraphOps.DIAMOND, 10, 10, 4, GraphOps.C_CLUSTER, 225,
            GraphOps.TEXT, 0, 0, 40, 12, GraphOps.C_FOREGROUND, GraphOps.ALIGN_CENTER | GraphOps.SHORTEN, 255, 1,
            GraphOps.STROKE_RECT, 0, 0, 99, 49, GraphOps.C_GRID, 255,
        };
        check(GraphOps.length(ops, 0) == 7 && GraphOps.length(ops, 7) == 9 && GraphOps.length(ops, 16) == 8, "step lengths");
        check(GraphOps.valid(ops, 2), "a complete frame is valid");
        check(!GraphOps.valid(ops, 1), "a text index outside the texts is invalid");
        check(!GraphOps.valid(java.util.Arrays.copyOf(ops, ops.length - 1), 2), "a cut-off frame is invalid");
        check(!GraphOps.valid(new int[] { 99, 0, 0 }, 0), "an unknown step is invalid");
        check(GraphOps.valid(new int[0], 0), "an empty frame is valid");
        check(!GraphOps.valid(new int[] { GraphOps.POLY, 0, 0, 10, 5, 1, 2 }, 0), "a polyline with missing points is invalid");

        // ---- colours: text and lines must be readable on the graph's dark panel
        int[] c = GraphColors.colors();
        check(c.length == GraphOps.C_COUNT, "a colour for every role");
        int bg = c[GraphOps.C_BACKGROUND];
        int[] textRoles = { GraphOps.C_FOREGROUND, GraphOps.C_SILVER };
        for (int r : textRoles) check(Palette.contrast(c[r], bg) >= 4.5, "text role " + r + " contrast " + Palette.contrast(c[r], bg));
        int[] lineRoles = { GraphOps.C_EVENTS, GraphOps.C_BYTES, GraphOps.C_GATE, GraphOps.C_CAPACITY, GraphOps.C_OVERFLOW, GraphOps.C_TICK,
                GraphOps.C_CLUSTER, GraphOps.C_PLAYBACK_MARKER, GraphOps.C_OUTPUT_MARKER, GraphOps.C_PIN, GraphOps.C_HOVER };
        for (int r : lineRoles) check(Palette.contrast(c[r], bg) >= 3.0, "line role " + r + " contrast " + Palette.contrast(c[r], bg));
        check(Palette.contrast(c[GraphOps.C_OVERLAY_TEXT], c[GraphOps.C_OVERLAY_BACKGROUND]) >= 7.0, "overlay text on the overlay");
        check(Palette.contrast(c[GraphOps.C_TIP_TEXT], c[GraphOps.C_TIP_BACKGROUND]) >= 7.0, "tip text on the tip");
        // The graph panel sits on the page: its edge must be visible against both page backgrounds (the page draws an outline of inputBorder).
        for (Palette p : new Palette[] { Palette.light(), Palette.dark() })
            check(Palette.contrast(p.inputBorder, p.background) >= 3.0, (p.dark ? "dark" : "light") + " graph outline against the page");
        check(GraphColors.withAlpha(0xFFFFFFFF, 128) == 0x80FFFFFF && GraphColors.withAlpha(0xFF102030, 255) == 0xFF102030, "withAlpha");

        // ---- touch arithmetic
        check(GraphGestures.wheelDelta(1f) == 0, "no pinch, no zoom");
        check(GraphGestures.wheelDelta(1.25f) == 120, "a pinch of 1.25 is one wheel notch in");
        check(GraphGestures.wheelDelta(0.8f) == -120, "a pinch of 0.8 is one wheel notch out");
        check(GraphGestures.wheelDelta(1.5625f) == 240, "two notches");
        check(GraphGestures.wheelDelta(0f) == 0 && GraphGestures.wheelDelta(-1f) == 0 && GraphGestures.wheelDelta(Float.NaN) == 0
                && GraphGestures.wheelDelta(Float.POSITIVE_INFINITY) == 0, "bad ratios are ignored");
        check(GraphGestures.wheelDelta(1000f) == 1200 && GraphGestures.wheelDelta(0.0001f) == -1200, "one step is limited");
        check(!GraphGestures.isDrag(10, 10, 12, 12, 8) && GraphGestures.isDrag(10, 10, 20, 10, 8) && !GraphGestures.isDrag(10, 10, 18, 10, 8), "drag slop");

        // ---- the report text
        // The core counts heading offsets with every CR LF as ONE position (find_summary_headings): they index the text without CRs.
        String raw = "Title\r\nWorkload\r\nrows\r\nQueue\r\nmore\r\n";
        String lf = raw.replace("\r", "");
        int wl = lf.indexOf("Workload"), q = lf.indexOf("Queue");
        AnalysisText t = new AnalysisText(raw, new int[] { wl, 8, q, 5 });
        check(t.text.equals("Title\nWorkload\nrows\nQueue\nmore\n"), "carriage returns removed");
        check(t.headings.length == 4 && t.text.substring(t.headings[0], t.headings[0] + t.headings[1]).equals("Workload")
                && t.text.substring(t.headings[2], t.headings[2] + t.headings[3]).equals("Queue"), "headings mark the text they name");
        // The same, on a report shaped like the real one: many lines, non-ASCII text, every heading must mark exactly its own line.
        String[] names = { "MIDI FILE", "WORKLOAD", "FORCED OVERRIDE PROJECTION", "PROCESSING MODEL", "QUEUE PROJECTION", "PER-NOTE PROJECTION", "EVENT CLUSTERS", "MESSAGE TYPES" };
        StringBuilder rep = new StringBuilder();
        java.util.ArrayList<Integer> coreOffsets = new java.util.ArrayList<Integer>();
        int position = 0;   // as the core counts it: UTF-16 units, CR LF once
        for (String name : names) {
            for (int i = 0; i < 3 + name.length() % 4; i++) {
                String body = i == 1 ? "File – café ♪ 🎵 rate  •  100" : "Row " + i + " of " + name.toLowerCase();
                rep.append(body).append("\r\n");
                position += body.length() + 1;
            }
            coreOffsets.add(position);
            coreOffsets.add(name.length());
            rep.append(name).append("\r\n");
            position += name.length() + 1;
            rep.append("\r\n");
            position += 1;
        }
        int[] spans = new int[coreOffsets.size()];
        for (int i = 0; i < spans.length; i++) spans[i] = coreOffsets.get(i);
        AnalysisText real = new AnalysisText(rep.toString(), spans);
        check(real.headings.length == spans.length, "all " + names.length + " headings are kept");
        for (int k = 0; k + 1 < real.headings.length; k += 2) {
            String marked = real.text.substring(real.headings[k], real.headings[k] + real.headings[k + 1]);
            check(marked.equals(names[k / 2]), "colour span " + (k / 2) + " marks exactly its heading, not \"" + marked + "\"");
        }
        // every character that is coloured belongs to a heading line: count them
        int coloured = 0;
        for (int k = 1; k < real.headings.length; k += 2) coloured += real.headings[k];
        int total = 0;
        for (String name : names) total += name.length();
        check(coloured == total, "only the heading letters are coloured (" + coloured + " of " + total + ")");
        // a span that would land in the middle of a line (a wrong offset) is dropped, never drawn on other letters
        AnalysisText wrong = new AnalysisText(raw, new int[] { 3, 8, wl + 1, 7 });
        check(wrong.headings.length == 0, "a span that is not a whole line is dropped");
        check(AnalysisText.isWholeLine("a\nbc\nd", 2, 2) && !AnalysisText.isWholeLine("a\nbc\nd", 2, 1) && !AnalysisText.isWholeLine("a\nbc\nd", 3, 1)
                && AnalysisText.isWholeLine("a\nbc\nd", 5, 1) && !AnalysisText.isWholeLine("a\nbc\nd", 0, 3) && !AnalysisText.isWholeLine("a", 0, 0), "whole-line test");
        AnalysisText empty = new AnalysisText(null, null);
        check(empty.text.isEmpty() && empty.headings.length == 0, "no text");
        AnalysisText bad = new AnalysisText("abc", new int[] { 2, 9, -1, 2 });
        check(bad.headings.length == 0, "out-of-range headings are dropped");
        check(AnalysisText.decimalText(" 12,5 ").equals("12.5") && AnalysisText.decimalText("100.000").equals("100.000")
                && AnalysisText.decimalText(null).isEmpty() && AnalysisText.decimalText("abc").equals("abc"), "decimal text");

        // ---- line widths (P14): the pin, the markers (dotted, dash-dot) and the capacity line (dashed) are as thick as the solid series line
        for (float d : new float[] { 1f, 1.5f, 2f, 2.625f, 3f, 3.5f, 4f }) {
            final float series = GraphOps.seriesWidth(d);
            final int p3 = Math.round(3 * d);
            check(series == Math.max(1, p3 / 2 + p3 % 2) && series >= 1f, "series width formula at density " + d);
            check(GraphOps.lineWidth(GraphOps.C_PIN, 10, d) == series && GraphOps.lineWidth(GraphOps.C_PLAYBACK_MARKER, 10, d) == series
                    && GraphOps.lineWidth(GraphOps.C_OUTPUT_MARKER, 10, d) == series && GraphOps.lineWidth(GraphOps.C_CAPACITY, 10, d) == series,
                    "pin, markers and capacity line are as thick as the solid line at density " + d);
            check(GraphOps.lineWidth(GraphOps.C_PIN, 10, d) <= 1.5f * d + 1f, "no longer the 3 to 3.5 dp of before at density " + d);
            check(GraphOps.lineWidth(GraphOps.C_GRID, 10, d) == 1f && GraphOps.lineWidth(GraphOps.C_TICK, 10, d) == 1f
                    && GraphOps.lineWidth(GraphOps.C_HOVER, 10, d) == 1f, "grid, ticks and hover keep their width");
            // the dotted line really is as wide as the solid one: the dots are as long as the line is wide, and the stroke is the same width
            final float[] dots = GraphOps.dash(2, d, GraphOps.lineWidth(GraphOps.C_PLAYBACK_MARKER, 10, d));
            check(series <= 1.5f || dots[0] == series, "dots as wide as the line at density " + d);
        }
        check(GraphOps.lineWidth(GraphOps.C_PIN, 200, 1f) == 20f, "a step that asks for more is not made thinner");
        if (args.length > 0) {
            String jni = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            check(jni.contains("const int plot_width = std::max(1, p3 / 2 + p3 % 2);") && jni.contains("const int p3 = s.px(3);"),
                    "the series width the page copies (GraphOps.seriesWidth) is still the core's formula");
        }

        // ---- the side margins come from the core (compact margins); the page no longer widens the canvas itself
        if (args.length > 0) {
            String jni = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            check(jni.contains("graph().set_compact_margins(true)"), "the Android analysis switches the core's compact side margins on");
            Path java = Paths.get(args[0]).toAbsolutePath().getParent().resolve("../../../../player/src/main/java/org/midibottleneck/player").normalize();
            String view = new String(Files.readAllBytes(java.resolve("AnalysisGraphView.java")), StandardCharsets.UTF_8);
            String opsSrc = new String(Files.readAllBytes(java.resolve("GraphOps.java")), StandardCharsets.UTF_8);
            check(!view.contains("extra") && !view.contains("modelWidth") && !opsSrc.contains("sideExtra") && !opsSrc.contains("CORE_SIDE_MARGIN"),
                    "the page's own canvas-widening is gone (the model gets the view's real width)");
        }
        check(AnalysisText.captionAndValue("Follow Playback")[0].equals("Follow") && AnalysisText.captionAndValue("Follow Playback")[1].equals("Playback")
                && AnalysisText.captionAndValue("Resolution Auto (25 ms)")[1].equals("Auto (25 ms)") && AnalysisText.captionAndValue("Resolution")[1].isEmpty()
                && AnalysisText.captionAndValue(null)[0].isEmpty(), "chip caption and value");

        // ---- pinch: the zoom follows the straight distance of the fingers, in any direction, and never stops because they are close
        {
            final float density = 2.625f, min = 4f * density;
            // the same distances along three directions: horizontal, vertical, diagonal (and a near-horizontal / near-vertical pair)
            final float[][] dirs = { { 1f, 0f }, { 0f, 1f }, { 0.7071f, 0.7071f }, { 0.9988f, 0.05f }, { 0.05f, 0.9988f } };
            int reference = Integer.MIN_VALUE;
            for (float[] dir : dirs) {
                GraphGestures.Pinch p = new GraphGestures.Pinch(min);
                float x0 = 500f, y0 = 900f;
                p.begin(GraphGestures.span(x0, y0, x0 + dir[0] * 300f, y0 + dir[1] * 300f));
                int closed = 0;
                // the fingers come together in 20 small moves from 300 px to 6 px apart (well inside the 27 dp that stopped ScaleGestureDetector)
                for (int i = 1; i <= 20; i++) {
                    float dist = 300f - (300f - 6f) * i / 20f;
                    closed += p.move(GraphGestures.span(x0, y0, x0 + dir[0] * dist, y0 + dir[1] * dist));
                }
                check(closed < -1000, "fingers closing along (" + dir[0] + "," + dir[1] + ") keep zooming out to the end (" + closed + ")");
                if (reference == Integer.MIN_VALUE) reference = closed;
                check(Math.abs(closed - reference) <= 2, "the direction of the fingers does not matter: " + closed + " vs " + reference);
                // and spreading again zooms in, from close together (the old detector would not restart below its minimum span)
                int back = 0;
                for (int i = 1; i <= 20; i++) {
                    float dist = 6f + (300f - 6f) * i / 20f;
                    back += p.move(GraphGestures.span(x0, y0, x0 + dir[0] * dist, y0 + dir[1] * dist));
                }
                check(back > 1000 && Math.abs(back + closed) <= 4, "spreading back from close together zooms in again by the same amount (" + back + ")");
            }
            check(Math.abs(GraphGestures.span(0, 0, 3, 4) - 5f) < 1e-4 && GraphGestures.span(7, 7, 7, 7) == 0f, "span is the straight distance");
            check(Math.abs(GraphGestures.span(0, 0, 0.1f, 100f) - GraphGestures.span(0, 0, 100f, 0.1f)) < 1e-3, "near-vertical equals near-horizontal");
            GraphGestures.Pinch solo = new GraphGestures.Pinch(min);
            check(solo.move(100f) == 0 && !solo.active(), "nothing before two fingers are down");
            solo.begin(200f);
            check(solo.active() && solo.move(200f) == 0 && solo.move(Float.NaN) == 0, "no movement, no zoom; a bad value is ignored");
            int slow = 0;
            for (int i = 1; i <= 400; i++) slow += solo.move(200f * (float) Math.pow(1.002, i));   // a very slow spread
            check(slow > 0 && Math.abs(slow - GraphGestures.wheelDelta((float) Math.pow(1.002, 400))) <= 12, "a slow pinch is not lost to rounding (" + slow + ")");
            solo.end();
            check(!solo.active() && solo.move(300f) == 0, "after the fingers lift nothing moves");
            GraphGestures.Pinch both = new GraphGestures.Pinch(min);
            both.begin(1f);   // fingers touching: counted as the minimum
            check(both.move(2f) == 0 && both.move(min) == 0 && both.move(min * 2) > 0, "below the minimum span counts as the minimum, and spreading from it zooms in");
        }
        // ---- one finger: sideways is the graph's, up or down is the page's; 24 px is a touch slop
        {
            final float s = 24f;
            check(GraphGestures.direction(100, 100, 100, 100, s, true) == GraphGestures.STILL && GraphGestures.direction(100, 100, 100, 124, s, true) == GraphGestures.STILL
                    && GraphGestures.direction(100, 100, 112, 112, s, true) == GraphGestures.STILL, "within the touch slop nothing is decided: a tap or a hold");
            check(GraphGestures.direction(100, 100, 100, 125, s, true) == GraphGestures.UP_DOWN && GraphGestures.direction(100, 100, 100, 75, s, true) == GraphGestures.UP_DOWN
                    && GraphGestures.direction(100, 100, 129, 130, s, true) == GraphGestures.UP_DOWN && GraphGestures.direction(100, 100, 71, 70, s, true) == GraphGestures.UP_DOWN, "higher than wide: the page scrolls");
            check(GraphGestures.direction(100, 100, 125, 100, s, true) == GraphGestures.SIDEWAYS && GraphGestures.direction(100, 100, 75, 100, s, true) == GraphGestures.SIDEWAYS
                    && GraphGestures.direction(100, 100, 130, 130, s, true) == GraphGestures.SIDEWAYS && GraphGestures.direction(100, 100, 400, 60, s, true) == GraphGestures.SIDEWAYS, "at least as wide as high: the graph's, however far up or down");
            check(GraphGestures.direction(100, 100, 115, 120, s, true) == GraphGestures.UNCLEAR, "a slanting drag too low for the page's own scrolling waits");
            check(GraphGestures.direction(100, 100, 100, 300, s, false) == GraphGestures.SIDEWAYS && GraphGestures.direction(100, 100, 115, 120, s, false) == GraphGestures.SIDEWAYS
                    && GraphGestures.direction(100, 100, 100, 110, s, false) == GraphGestures.STILL, "where nothing scrolls (full screen) every drag is the graph's, as before");
        }
        check(GraphOps.dash(0, 2f, 7f) == null && GraphOps.dash(9, 2f, 7f) == null, "solid and unknown dash kinds are plain lines");
        check(java.util.Arrays.equals(GraphOps.dash(1, 2f, 1f), new float[] { 10f, 6f }) && java.util.Arrays.equals(GraphOps.dash(2, 2f, 1f), new float[] { 2f, 4f })
                && java.util.Arrays.equals(GraphOps.dash(3, 2f, 1f), new float[] { 10f, 4f, 2f, 4f }), "thin lines keep the desktop's patterns");
        check(java.util.Arrays.equals(GraphOps.dash(2, 2f, 7f), new float[] { 7f, 7f * 1.2f }) && java.util.Arrays.equals(GraphOps.dash(3, 2f, 7f), new float[] { 10f, 4f, 7f, 4f }),
                "thick lines get dots as wide as the line");

        // ---- the chips' words, the graph's height, the full-screen state
        check(AnalysisText.followChip(0).equals("Follow Off") && AnalysisText.followChip(1).equals("Follow Playback") && AnalysisText.followChip(2).equals("Follow MIDI output")
                && AnalysisText.followChip(9).equals("Follow Off"), "Follow chip labels");
        check(AnalysisText.FOLLOW_ITEMS.length == 3 && AnalysisText.FOLLOW_ITEMS[1].equals("Playback timeline") && AnalysisText.FOLLOW_ITEMS[2].equals("MIDI output"),
                "the Follow list keeps the desktop's three choices");
        check(AnalysisText.stepChip("Auto (25 ms)").equals("Resolution Auto (25 ms)") && AnalysisText.stepChip("100 ms").equals("Resolution 100 ms")
                && AnalysisText.stepChip("Custom: 12.5 ms").equals("Resolution Custom: 12.5 ms") && AnalysisText.stepChip("").equals("Resolution") && AnalysisText.stepChip(null).equals("Resolution"),
                "Resolution chip labels");
        check(AnalysisText.STATS_CHIP.equals("Stats") && AnalysisText.followDescription(2).contains("MIDI output") && AnalysisText.followDescription(-4).contains("Off"), "chip words");
        check(AnalysisText.graphHeightDp(300f) == 340f && AnalysisText.graphHeightDp(1000f) == 520f && AnalysisText.graphHeightDp(800f) == 496f, "graph height limits");
        check(AnalysisText.zoomButtonHeight(2000, 176, 160, 128) == 160 && AnalysisText.zoomButtonHeight(744, 176, 160, 128) == 142 && AnalysisText.zoomButtonHeight(300, 176, 160, 128) == 128, "the zoom buttons get lower with the graph");
        check(AnalysisText.graphHeightSideways(980, 190, 720, 1360) == 790 && AnalysisText.graphHeightSideways(900, 190, 720, 1360) == 1360 && AnalysisText.graphHeightSideways(910, 190, 720, 1360) == 720, "sideways: the room under the chips, the usual height when that is too little");
        check(AnalysisText.graphHeightDp(800f) > Math.min(460f, 800f * 0.55f) && AnalysisText.graphHeightDp(640f) > Math.min(460f, 640f * 0.55f), "taller than before (55 percent, at most 460 dp)");
        check(AnalysisText.fullScreenOrientation(true) == 6 && AnalysisText.fullScreenOrientation(false) == -1, "full screen asks for sideways (sensor landscape), the end for the user's own choice");
        check(AnalysisText.STATE_FULL_SCREEN.length() > 0 && !AnalysisText.fullScreenDescription(true).equals(AnalysisText.fullScreenDescription(false))
                && AnalysisText.fullScreenDescription(false).toLowerCase().contains("full screen") && AnalysisText.fullScreenDescription(true).toLowerCase().contains("back"),
                "full-screen button words");
        // the chips are drawn with existing palette pairs: text on the chip fill and on the checked fill, the outline against the page
        for (Palette p : new Palette[] { Palette.light(), Palette.dark() }) {
            final String name = p.dark ? "dark" : "light";
            check(Palette.contrast(p.text, p.surface) >= 4.5 && Palette.contrast(p.accentText, p.surface) >= 4.5, name + " chip text on the chip");
            check(Palette.contrast(p.text, p.tonal) >= 4.5 && Palette.contrast(p.text, p.tonalPressed) >= 4.5 && Palette.contrast(p.accentText, p.tonal) >= 4.5, name + " text on a ticked or pressed chip");
            check(Palette.contrast(p.textSecondary, p.surface) >= 4.5 && Palette.contrast(p.inputBorder, p.background) >= 3.0, name + " arrow and outline");
        }

        // ---- the inspection table (prompt 016): one pair per row, notes under it, the placeholder case
        {
            AnalysisInspectionTable tb = AnalysisInspectionTable.parse("Time\t1.500 s\nRange\t1.0 s - 2.0 s\nMost simultaneous events\t12\n\u0001Waiting-time limit 5 ms\n\u0001Predicted buffer clear in this range\n");
            check(tb.rowCount() == 3 && !tb.isEmpty() && tb.rows.get(0).label.equals("Time") && tb.rows.get(0).value.equals("1.500 s")
                    && tb.rows.get(2).label.equals("Most simultaneous events") && tb.rows.get(2).value.equals("12"), "table rows: one pair per row, in reading order");
            check(tb.notes.size() == 2 && tb.notes.get(0).equals("Waiting-time limit 5 ms") && tb.notes.get(1).startsWith("Predicted buffer"), "table notes are full-width lines");
            check(!AnalysisInspectionTable.shaded(0) && AnalysisInspectionTable.shaded(1) && !AnalysisInspectionTable.shaded(2) && AnalysisInspectionTable.shaded(3), "every second row is shaded");
            check(AnalysisInspectionTable.parse("").isEmpty() && AnalysisInspectionTable.parse(null).isEmpty() && AnalysisInspectionTable.parse("\n").rowCount() == 0, "no facts: empty table (the placeholder shows)");
            check(AnalysisInspectionTable.parse("\u0001only a note\n").isEmpty(), "a note alone is no table");
            check(AnalysisInspectionTable.parse("A\tB").rowCount() == 1 && AnalysisInspectionTable.parse("Lonely\n").rows.get(0).value.isEmpty()
                    && AnalysisInspectionTable.parse("A\tB\r\nC\tD\r\n").rowCount() == 2, "no final line feed, a label without a value, CR LF");
            check(AnalysisInspectionTable.rowDescription(tb.rows.get(1)).equals("Range: 1.0 s - 2.0 s"), "row description for a screen reader");
            check(PlayerBridge.YT_INSPECTION_TABLE == 5 && PlayerBridge.YT_COUNT == 6, "the table text slot");
        }

        // ---- constants in step with player_jni.cpp
        if (args.length > 0) {
            String cpp = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
            sameEnum(cpp, "enum GraphOp {", GraphOps.class, "OP_", "", null);
            sameEnum(cpp, "enum GraphColor {", GraphOps.class, "GC_", "C_", "C_COUNT");
            sameEnum(cpp, "enum AnalysisNum {", PlayerBridge.class, "Y_", "Y_", "Y_COUNT");
            sameEnum(cpp, "enum AnalysisText {", PlayerBridge.class, "YT_", "YT_", "YT_COUNT");
            sameEnum(cpp, "enum AnalysisAction {", PlayerBridge.class, "Z_", "Z_", null);
            check(cpp.contains("OP_FILL, OP_STROKE_RECT, OP_LINE, OP_POLY, OP_DIAMOND, OP_TEXT"), "step list");
            check(PlayerBridge.YF_COUNT == 5, "five fixed texts");
        }
        if (failures > 0) {
            System.out.println(failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("AnalysisHostTest: all checks passed");
    }
}

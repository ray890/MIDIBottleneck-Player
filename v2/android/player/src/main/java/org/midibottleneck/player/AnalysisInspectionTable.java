package org.midibottleneck.player;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * The inspection box of the Analysis page as a table (prompt 016): the lines the shared core hands over
 * (PlayerBridge.YT_INSPECTION_TABLE) read into rows and notes. The phone shows ONE label/value pair per row (the label at
 * the left in normal weight, the value at the right in bold), every second row lightly shaded; the notes are full-width small
 * lines under the table. Format of the text: "label" TAB "value" per cell line; a note line starts with U+0001; lines end with
 * a line feed (a missing last line feed is fine). An empty text means no table (nothing hovered or pinned yet). No Android
 * classes, so the host test runs it.
 */
final class AnalysisInspectionTable {
    /** Starts a note line (full-width text under the table). */
    static final char NOTE_MARK = '\u0001';

    /** One label/value pair. */
    static final class Row {
        final String label, value;
        Row(String label, String value) { this.label = label; this.value = value; }
    }

    final List<Row> rows;
    final List<String> notes;

    private AnalysisInspectionTable(List<Row> rows, List<String> notes) {
        this.rows = Collections.unmodifiableList(rows);
        this.notes = Collections.unmodifiableList(notes);
    }

    /** Reads the core's table lines; null or empty text, or text without any fact, gives an empty table. */
    static AnalysisInspectionTable parse(String lines) {
        final List<Row> rows = new ArrayList<Row>();
        final List<String> notes = new ArrayList<String>();
        if (lines != null) {
            for (String line : lines.replace("\r", "").split("\n")) {
                if (line.isEmpty()) continue;
                if (line.charAt(0) == NOTE_MARK) {
                    final String note = line.substring(1).trim();
                    if (!note.isEmpty()) notes.add(note);
                    continue;
                }
                final int tab = line.indexOf('\t');
                if (tab < 0) rows.add(new Row(line.trim(), ""));
                else rows.add(new Row(line.substring(0, tab).trim(), line.substring(tab + 1).trim()));
            }
        }
        return new AnalysisInspectionTable(rows, notes);
    }

    /** True while there is no fact to show (the page then shows its placeholder text). */
    boolean isEmpty() { return rows.isEmpty(); }

    /** True for the rows drawn with the light shade: every second one, starting with the second. */
    static boolean shaded(int rowIndex) { return rowIndex % 2 == 1; }

    /** The number of table rows: one per pair, whatever the width (the desktop windows put two pairs on a line, the phone never). */
    int rowCount() { return rows.size(); }

    /** What a screen reader says for one row. */
    static String rowDescription(Row row) { return row.value.isEmpty() ? row.label : row.label + ": " + row.value; }
}

package org.midibottleneck.player;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/**
 * (project decision of 12-23): the app's own copy of the bank of FM sounds the user chose. Android gives a document
 * without a path, so the file is copied under its own name (its ending says what a TMB is, and the name is shown) into a new numbered
 * folder; the copy in use is deleted only after the synth accepted the new one. No Android class: FmBankFileHostTest runs it.
 */
final class FmBankStore {
    /** Gives the copy to the synth: null = it plays now, otherwise one sentence why not. */
    interface Core { String load(String path); }

    static final String TOO_LARGE = "This file is too large to be a bank of FM sounds.";   // fm_bank_file.cpp says the same
    private static final String NO_ROOM = "The file could not be copied: there may not be enough free storage.";

    private final File base;
    private final long max;

    FmBankStore(File base, long max) { this.base = base; this.max = max; }

    /** size: what the document says it is, or -1; nothing is read when that is too much already. Null on success, else one sentence. */
    String take(InputStream in, long size, String shownName, Core core) {
        if (size > max) return TOO_LARGE;
        final String name = fileName(shownName);
        if (in == null) return "The file " + name + " could not be opened.";
        int number = 1;
        final File[] old = folders();
        for (File f : old) number = Math.max(number, number(f) + 1);
        final File folder = new File(base, Integer.toString(number));
        final File copy = new File(folder, name);
        String problem = folder.mkdirs() ? copy(in, copy, name) : NO_ROOM;
        if (problem == null) problem = core.load(copy.getPath());
        if (problem != null) delete(folder);
        else for (File f : old) delete(f);
        return problem;
    }

    private String copy(InputStream in, File to, String name) {
        try {
            final FileOutputStream out = new FileOutputStream(to);
            try {
                final byte[] buffer = new byte[64 * 1024];
                long total = 0;
                for (int n = 0; n >= 0; ) {
                    out.write(buffer, 0, n);
                    try { n = in.read(buffer); }
                    catch (IOException e) { return "The file " + name + " could not be read."; }
                    total += Math.max(0, n);
                    if (total > max) return TOO_LARGE;
                }
                return null;
            } finally {
                out.close();
            }
        } catch (IOException e) {
            return NO_ROOM;
        }
    }

    /** The path as it is remembered: without the app's folder, which can change when the app is moved. */
    String remembered(String path) {
        final String start = base.getPath() + File.separator;
        return path.startsWith(start) ? path.substring(start.length()) : path;
    }

    String path(String remembered) { return remembered.isEmpty() ? "" : new File(base, remembered).getPath(); }

    /** The document's name as a file name: no folder in it, at most 200 bytes, the ending kept. */
    static String fileName(String shown) {
        String s = shown == null ? "" : shown.replaceAll("[/\\\\\\x00-\\x1f\\x7f]", "_").trim();
        if (s.isEmpty() || s.equals(".") || s.equals("..")) s = "FM sounds";
        final int dot = s.lastIndexOf('.');
        final String end = dot > 0 && s.length() - dot <= 6 ? s.substring(dot) : "";
        String stem = s.substring(0, s.length() - end.length());
        while ((stem + end).getBytes(StandardCharsets.UTF_8).length > 200)
            stem = stem.substring(0, stem.offsetByCodePoints(stem.length(), -1));   // whole characters only
        return stem + end;
    }

    private File[] folders() {
        final File[] all = base.listFiles();
        return all == null ? new File[0] : all;
    }

    private static int number(File f) {
        try { return Integer.parseInt(f.getName()); } catch (NumberFormatException e) { return 0; }
    }

    private static void delete(File folder) {
        final File[] in = folder.listFiles();
        if (in != null) for (File f : in) f.delete();
        folder.delete();
    }
}

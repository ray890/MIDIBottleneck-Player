package org.midibottleneck.player;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;

/** (project decision of 12-23): the FM page's sound list and the app's copy of the user's bank. args: a good bank file, the Windows page, a folder to write in. */
public final class FmBankFileHostTest {
    private static int checks, failures;
    private static void check(boolean ok, String what) { checks++; if (!ok) { failures++; System.out.println("FAIL: " + what); } }

    /** Stands for the synth: accepts an OP2 bank and nothing else. */
    private static final class Synth implements FmBankStore.Core {
        String path = "";
        int asked;
        boolean oldThere;
        @Override public String load(String p) {
            asked++;
            oldThere = path.isEmpty() || new File(path).isFile();
            try {
                final byte[] b = Files.readAllBytes(new File(p).toPath());
                if (b.length < 8 || !new String(b, 0, 8, StandardCharsets.ISO_8859_1).equals("#OPL_II#")) return "not a bank";
            } catch (IOException e) { return "gone"; }
            path = p;
            return null;
        }
    }

    private static int files(File f) {
        final File[] in = f.listFiles();
        if (in == null) return f.isFile() ? 1 : 0;
        int n = 0;
        for (File x : in) n += files(x);
        return n;
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 3 || !new File(args[0]).isFile() || !new File(args[1]).isFile()) { System.out.println("ERROR: usage: FmBankFileHostTest <bank.op2> <fm_settings_page.inc> <folder>"); System.exit(2); }
        final byte[] good = Files.readAllBytes(new File(args[0]).toPath());
        final File base = new File(Files.createTempDirectory(Files.createDirectories(new File(args[2]).toPath()), "fmbank").toFile(), "bank");
        final FmBankStore store = new FmBankStore(base, good.length);   // the good file is exactly as large as is allowed
        final Synth synth = new Synth();

        check(store.take(new ByteArrayInputStream(good), good.length, "dmxopl.op2", synth) == null, "a good file is taken, also in a folder that is not there yet");
        final String first = synth.path;
        check(new File(first).getName().equals("dmxopl.op2") && Arrays.equals(Files.readAllBytes(new File(first).toPath()), good), "the copy has the file's name and bytes: " + first);
        check(store.path(store.remembered(first)).equals(first) && !store.remembered(first).contains(base.getPath()), "remembered without the app's folder: " + store.remembered(first));
        check(store.path("").isEmpty(), "nothing remembered is no path");

        check("not a bank".equals(store.take(new ByteArrayInputStream(new byte[100]), 100, "dmxopl.op2", synth)), "a refused file: the synth's sentence");
        check(new File(first).isFile() && files(base) == 1, "a refused file leaves the copy in use, and no other");

        final int asked = synth.asked;
        final InputStream never = new InputStream() { @Override public int read() throws IOException { throw new AssertionError("read"); } };
        check(FmBankStore.TOO_LARGE.equals(store.take(never, good.length + 1, "big.wopl", synth)), "too large by its own word: nothing is read");
        check(FmBankStore.TOO_LARGE.equals(store.take(new ByteArrayInputStream(new byte[good.length + 1]), -1, "big.wopl", synth)), "too large, its size unknown");
        check("The file gone.tmb could not be opened.".equals(store.take(null, -1, "gone.tmb", synth)), "a missing file");
        final InputStream breaks = new InputStream() {
            @Override public int read() throws IOException { throw new IOException("away"); }
            @Override public int read(byte[] b, int o, int n) throws IOException { throw new IOException("away"); }
        };
        check("The file half.tmb could not be read.".equals(store.take(breaks, -1, "half.tmb", synth)), "a file that stops being readable");
        check(synth.asked == asked && new File(first).isFile() && files(base) == 1, "none of these reached the synth or left a file");

        check(store.take(new ByteArrayInputStream(good), -1, "dmxopl.op2", synth) == null && !synth.path.equals(first), "the same name again: a copy of its own");
        check(synth.oldThere && !new File(first).exists() && files(base) == 1, "the earlier copy was there until the new one was accepted, then it went");

        check(FmBankStore.fileName("../a/b\\c.tmb").equals(".._a_b_c.tmb"), "no folder in a name: " + FmBankStore.fileName("../a/b\\c.tmb"));
        check(FmBankStore.fileName(null).equals("FM sounds") && FmBankStore.fileName("..").equals("FM sounds"), "a document without a name");
        final char[] many = new char[300];
        Arrays.fill(many, '\u97f3');
        final String cut = FmBankStore.fileName(new String(many) + ".tmb");
        check(cut.endsWith("\u97f3.tmb") && cut.getBytes(StandardCharsets.UTF_8).length <= 200, "a long name is cut before its ending");

        final FmSoundList l = new FmSoundList();
        l.add("A", 0, false); l.add("B", 1, false); l.addFile("x.op2", false, true); l.add("DX7", 2, false); l.addDx7File("x.op2", false, true);
        check(l.lines.equals(Arrays.asList("A", "B", "x.op2 (file)", "From a file...", FmSoundList.DIVIDER, "DX7")), "the lines and their order: " + l.lines);
        check(l.selected == 2 && l.kind(2) == FmSoundList.IS_FILE && l.kind(3) == FmSoundList.IS_OPEN && l.kind(4) == FmSoundList.IS_DIVIDER && l.kind(5) == 2 && l.kind(9) == FmSoundList.IS_DIVIDER, "what each line is");
        check(!l.isPick(2), "the line in force told again, late too, is no pick");
        check(l.isPick(0) && !l.isPick(0) && l.isPick(2), "another line is one pick, and so is the way back");
        check(l.isPick(3), "From a file... is a pick");
        l.back();
        check(!l.isPick(2) && l.isPick(3), "the set in force shows again, and From a file... can be picked again");
        final FmSoundList none = new FmSoundList();
        none.add("A", 0, true); none.addFile("", false, false); none.addDx7File("", true, false);
        final FmSoundList unknown = new FmSoundList();
        unknown.add("A", 0, false);
        check(!unknown.isPick(0), "nothing in force: the first line, which the list shows then, is no pick");
        check(none.lines.size() == 3 && none.selected == 0, "no file was ever chosen: no line for it");
        final FmSoundList dx = new FmSoundList();
        dx.add("A", 0, false); dx.addFile("x.syx", true, true); dx.add("DX7", 1, false); dx.addDx7File("x.syx", true, true);
        check(dx.lines.equals(Arrays.asList("A", "From a file...", FmSoundList.DIVIDER, "DX7", "x.syx (file)")) && dx.selected == 4 && dx.kind(4) == FmSoundList.IS_FILE, "a DX7 file is the last line, below the divider: " + dx.lines);
        check(!dx.isPick(4) && dx.isPick(0), "a DX7 file in force: its own line is no pick, another is");
        check(FmSoundList.fileInForce(true, 1) && !FmSoundList.fileInForce(false, 1) && FmSoundList.fileInForce(false, 2) && !FmSoundList.fileInForce(true, 0) && !FmSoundList.fileInForce(false, 0), "when the file is the set in force");
        check(FmSoundList.isDefault(true, 2, 1, 2) && !FmSoundList.isDefault(false, 0, 1, 0) && !FmSoundList.isDefault(true, 3, 1, 2) && FmSoundList.isDefault(false, 0, 0, 0), "only a set of the default mode is the default");
        final String win = new String(Files.readAllBytes(new File(args[1]).toPath()), StandardCharsets.UTF_8);
        for (String s : new String[] { FmSoundList.DIVIDER, FmSoundList.OPEN, FmSoundList.FILE_MARK }) check(win.contains("L\"" + s + "\""), "the Windows page has the same words: " + s);
        check(FmSoundList.about("Doom OP2 bank", new String[] { "One.", "Two." }, "").equals("Doom OP2 bank. One. Two."), "what the file is");
        check(FmSoundList.about("", new String[0], "Gone.").equals("Gone."), "why it does not play");
        System.out.println("FmBankFileHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}

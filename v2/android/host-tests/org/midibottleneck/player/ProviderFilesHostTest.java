package org.midibottleneck.player;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/** the working copy of a sound bank load, and the size of an imported preset file. */
public final class ProviderFilesHostTest {
    private static int failed;

    private static void check(boolean ok, String what) {
        if (!ok) { failed++; System.out.println("FAIL " + what); }
    }

    public static void main(String[] args) throws Exception {
        File dir = Files.createTempDirectory("revand").toFile();
        LoadCopies copies = new LoadCopies("dls-load-");
        File old = new File(dir, "dls-load-left.tmp"), other = new File(dir, "other.tmp");
        new FileOutputStream(old).close();
        new FileOutputStream(other).close();
        File used = copies.create(dir);
        copies.deleteStale(dir);
        check(used.exists(), "the copy of a running load is kept");
        check(!old.exists(), "a copy left by an earlier run is deleted");
        check(other.exists(), "other cache files are kept");
        copies.finish(used);
        check(!used.exists(), "a finished load deletes its copy");
        copies.deleteStale(null);
        other.delete();
        dir.delete();

        byte[] big = new byte[(1 << 20) + 70000];
        java.util.Arrays.fill(big, (byte) 'a');
        byte[] got = ChannelPresetStore.readWhole(new ByteArrayInputStream(big), ChannelPresetStore.MAX_IMPORT_BYTES);
        check(got != null && got.length == big.length, "a preset file over 1 MB is read whole");
        check(ChannelPresetStore.readWhole(new ByteArrayInputStream(new byte[101]), 100) == null, "one byte too many is refused");
        check(ChannelPresetStore.readWhole(new ByteArrayInputStream(new byte[100]), 100).length == 100, "exactly the limit is read");
        check(ChannelPresetStore.readWhole(new ByteArrayInputStream(new byte[0]), 100).length == 0, "an empty file is empty");

        if (args.length > 0) {   // the screens go through the helpers above
            String dls = read(args[0] + "/DlsLoader.java"), pre = read(args[0] + "/ChannelPresetDialogs.java");
            check(dls.contains("COPIES.create(") && dls.contains("COPIES.finish(copy)") && dls.contains("COPIES.deleteStale("), "DlsLoader uses LoadCopies");
            check(!dls.contains("copy.delete()"), "DlsLoader deletes no copy itself");
            check(pre.contains("ChannelPresetStore.readWhole(") && pre.contains("tooLargeMessage()"), "the import reads the whole file or says why not");
        } else { failed++; System.out.println("ERROR the source folder was not given"); }
        System.out.println(failed == 0 ? "ProviderFilesHostTest: PASS" : "ProviderFilesHostTest: " + failed + " FAILED");
        System.exit(failed == 0 ? 0 : 1);
    }

    private static String read(String path) throws Exception {
        return new String(Files.readAllBytes(new File(path).toPath()), StandardCharsets.UTF_8);
    }
}

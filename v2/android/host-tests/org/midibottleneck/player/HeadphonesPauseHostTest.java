package org.midibottleneck.player;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import org.midibottleneck.words.HeadphonesPause;

/** "Pause when headphones are pulled out": when the player pauses. The Synth app has no such switch. Argument: v2/android. */
public final class HeadphonesPauseHostTest {
    private static int failed;
    private static void check(boolean ok, String what) { if (!ok) { failed++; System.out.println("FAIL: " + what); } }

    public static void main(String[] a) throws Exception {
        if (a.length < 1 || !new File(a[0], "companion-bass/src/main").isDirectory()) { System.out.println("HeadphonesPauseHostTest: ERROR v2/android was not given"); System.exit(1); }
        check(HeadphonesPause.on(null), "on at first start");
        check(HeadphonesPause.on(true) && !HeadphonesPause.on(false), "the stored choice counts");
        // switch, sound from this phone, playing
        check(HeadphonesPause.soundHere(true, false), "a built-in synth sounds on this phone");
        check(HeadphonesPause.soundHere(false, true), "our Synth app sounds on this phone");
        check(!HeadphonesPause.soundHere(false, false), "a USB or Bluetooth device, another app or None does not");
        check(HeadphonesPause.pausesSong(true, HeadphonesPause.soundHere(false, true), true), "a song on our Synth app pauses");
        check(HeadphonesPause.pausesSong(true, true, true), "a song on a built-in synth pauses");
        check(!HeadphonesPause.pausesSong(false, true, true), "switch off: plays on");
        check(!HeadphonesPause.pausesSong(true, false, true), "another output: plays on");
        check(!HeadphonesPause.pausesSong(true, true, false), "not playing (paused or stopped): nothing, so a paused song never starts");
        int read = 0;
        for (File f : new File(a[0], "companion-bass/src/main/java/org/midibottleneck/bassynth").listFiles()) {
            final String s = new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
            read++;
            check(!s.contains("HeadphonesPause") && !s.contains("BECOMING_NOISY"), "the Synth app does nothing about headphones: " + f.getName());
        }
        check(read > 20, "the Synth app's source was read");
        System.out.println(failed == 0 ? "HeadphonesPauseHostTest: PASS" : "HeadphonesPauseHostTest: " + failed + " FAILED");
        System.exit(failed == 0 ? 0 : 1);
    }
}

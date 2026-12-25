package org.midibottleneck.player;

import java.lang.reflect.Field;
import java.lang.reflect.Modifier;

/**
 * every in-app help text of the Android player is split into short blocks (separated by a blank line), none longer
 * than about 300 characters, so a help window is easy to scan. Covers SynthTabText.Help and UsbSendTexts.
 */
public final class HelpBlocksHostTest {
    static final int MAX_BLOCK = 300;
    static int failures = 0, checked = 0, blocks = 0;

    static void check(boolean ok, String what) { if (!ok) { failures++; System.out.println("FAIL: " + what); } }

    static void scan(Class<?> c) throws Exception {
        for (Field f : c.getDeclaredFields()) {
            if (!Modifier.isStatic(f.getModifiers()) || f.getType() != String.class) continue;
            f.setAccessible(true);
            String s = (String) f.get(null);
            String name = c.getSimpleName() + "." + f.getName();
            if (s == null || s.length() < 20) continue;
            checked++;
            for (String p : s.split("\n\n", -1)) {
                blocks++;
                check(p.length() <= MAX_BLOCK, name + " has a block of " + p.length() + " characters (limit " + MAX_BLOCK + ")");
                check(p.length() > 0 && p.equals(p.trim()), name + " has an empty block or stray spaces or line breaks around a block");
            }
        }
    }

    public static void main(String[] args) throws Exception {
        scan(UsbSendTexts.class);
        for (Class<?> c : SynthTabText.class.getDeclaredClasses()) if (c.getSimpleName().equals("Help")) scan(c);
        check(checked > 40, "found the help texts (" + checked + ")");
        System.out.println("HelpBlocksHostTest: " + checked + " texts, " + blocks + " blocks, " + failures + " failures");
        if (failures > 0) System.exit(1);
    }
}

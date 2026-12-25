package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;
import org.midibottleneck.core.route.FakeMidiRoute;
import org.midibottleneck.core.route.MidiRoute;

/**
 * the identity of an output unplugged during a play session and how it is found again, and the catalog the
 * native player asks "was it unplugged?" (through {@link OutputOpener#forBridge}). Plain Java, no Android classes.
 */
public final class OutputReturnHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    /** A direct-USB-like route with a settable list and identities. */
    static final class UsbLike implements MidiRoute {
        String[] names;
        String[] ids;
        boolean permission = true;
        UsbLike(String[] names, String[] ids) { this.names = names; this.ids = ids; }
        @Override public String name() { return "Direct"; }
        @Override public boolean isAvailable() { return true; }
        @Override public boolean isDirectUsb() { return true; }
        @Override public String[] listDevices() { return names.clone(); }
        @Override public String open(int index) { return null; }
        @Override public void close() {}
        @Override public boolean isOpen() { return false; }
        @Override public boolean sendShort(int packed) { return false; }
        @Override public boolean sendLong(byte[] d, int o, int l) { return false; }
        @Override public void beginBatch() {}
        @Override public void endBatch() {}
        @Override public void panic() {}
        @Override public boolean needsPermission(String deviceName) { return !permission; }
        @Override public String deviceIdentity(String deviceName) {
            for (int i = 0; i < names.length; i++) if (names[i].equals(deviceName)) return ids[i];
            return "";
        }
    }

    static void testMatching() {
        OutputReturn usb = new OutputReturn(true, "USB2.0-MIDI (direct USB)", "1a86:752d:");
        check(usb.matches(true, "USB2.0-MIDI (direct USB)", "1a86:752d:"), "same cable");
        check(usb.matches(true, "USB2.0-MIDI (direct USB)", "1a86:752d:ABC"), "a serial that could not be read before does not count against it");
        check(!usb.matches(false, "USB2.0-MIDI (direct USB)", "1a86:752d:"), "the other route kind is another entry");
        check(!usb.matches(true, "USB2.0-MIDI", "1a86:752d:"), "another name");
        check(!usb.matches(true, "USB2.0-MIDI (direct USB)", "1a86:0001:"), "another product");
        OutputReturn two = new OutputReturn(true, "Cable (direct USB)", "1a86:752d:AAA");
        check(two.matches(true, "Cable (direct USB)", "1a86:752d:AAA"), "same serial");
        check(!two.matches(true, "Cable (direct USB)", "1a86:752d:BBB"), "two identical cables with different serials are told apart");
        check(two.matches(true, "Cable (direct USB)", ""), "a device whose identity cannot be read counts by name");
        OutputReturn service = new OutputReturn(false, "Keyboard", "");
        check(service.matches(false, "Keyboard", "") && !service.matches(true, "Keyboard", ""), "Android's MIDI service entries match by name");
        check(OutputReturn.of(null, null) == null, "None is nothing to return to");
    }

    static void testFind() {
        UsbLike usb = new UsbLike(new String[] {"Piano (direct USB)"}, new String[] {"0001:0002:S1"});
        FakeMidiRoute synthLike = new FakeMidiRoute();
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {usb, synthLike});
        catalog.list(0);
        catalog.list(1);
        OutputReturn want = OutputReturn.of(catalog, catalog.resolve(1));
        check(want != null && want.directUsb && want.hardware.equals("0001:0002:S1"), "the selected device is remembered with its identity");
        check(OutputReturn.find(catalog, want) == 1, "found at its position");
        usb.names = new String[] {"Other (direct USB)", "Piano (direct USB)"};
        usb.ids = new String[] {"0009:0009:", "0001:0002:S1"};
        catalog.list(0);
        check(OutputReturn.find(catalog, want) == 2, "found again after the list changed");
        usb.ids = new String[] {"0009:0009:", "0001:0002:S2"};
        check(OutputReturn.find(catalog, want) == -1, "a different physical device with the same name is not it");
        usb.names = new String[] {"Other (direct USB)"};
        usb.ids = new String[] {"0009:0009:"};
        catalog.list(0);
        check(OutputReturn.find(catalog, want) == -1, "still unplugged");
        check(OutputReturn.find(catalog, null) == -1, "nothing remembered");
        // never a prompt unprompted: the host asks the catalog before switching back
        usb.names = new String[] {"Piano (direct USB)"};
        usb.ids = new String[] {"0001:0002:"};
        usb.permission = false;
        catalog.list(0);
        int p = OutputReturn.find(catalog, want);
        check(p == 1 && catalog.needsPermission(catalog.resolve(p)), "back, but Android has not allowed it yet: the host must not ask");
    }

    static void testBridgeAnswer() {
        FakeMidiRoute fake = new FakeMidiRoute();
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {fake});
        catalog.list(0);
        Object opener = OutputOpenerTestAccess.create(catalog);
        final int[] told = new int[1];
        ((OutputOpener) opener).setUnplugListener(new Runnable() { @Override public void run() { told[0]++; } });
        PlayerBridge.OutputCatalog bridge = OutputOpenerTestAccess.forBridge(opener);
        check(!bridge.outputUnplugged() && told[0] == 0, "nothing lost: no");
        check(catalog.open(0, 0, "Fake keyboard") == null, "open");
        fake.failCable();
        fake.shownDevices = new String[] {"Fake keyboard", "Fake module - port 2"};
        check(!bridge.outputUnplugged() && told[0] == 0, "a failing cable: no, the front end is not told");
        check(catalog.open(0, 0, "Fake keyboard") == null, "open again");
        fake.unplug();
        check(bridge.outputUnplugged() && told[0] == 1, "an unplug: yes, and the front end is told once");
        check(!bridge.outputUnplugged() && told[0] == 1, "the loss is consumed");
        OutputOpenerTestAccess.shutdown(opener);
    }

    /** a device list that loses the device and gets it back, with the waiting rules on top. */
    static void testVanishAndReturn() {
        UsbLike usb = new UsbLike(new String[] {"Synth (direct USB)", "Twin (direct USB)"}, new String[] {"0582:0001:S1", "0582:0001:S9"});
        RouteCatalog catalog = new RouteCatalog(new MidiRoute[] {usb});
        catalog.list(0);
        OutputReturn want = OutputReturn.of(catalog, catalog.resolve(1));
        OutputReturn.Waiting w = new OutputReturn.Waiting();
        w.unplugged(want);
        usb.names = new String[] {"Twin (direct USB)"};
        usb.ids = new String[] {"0582:0001:S9"};
        catalog.list(0);
        check(OutputReturn.find(catalog, want) == -1, "vanished: not found (the other device is not taken)");
        check(w.onList(false, true, false) == OutputReturn.Waiting.Step.NOTHING && w.awaited() == want, "vanished: still waited for");
        usb.names = new String[] {"Twin (direct USB)", "Synth (direct USB)"};
        usb.ids = new String[] {"0582:0001:S9", "0582:0001:S2"};
        catalog.list(0);
        check(OutputReturn.find(catalog, want) == -1, "a same-named device with another serial is not taken");
        usb.ids = new String[] {"0582:0001:S9", "0582:0001:S1"};
        usb.permission = false;   // Android forgets a direct USB device's permission when it is unplugged
        int p = OutputReturn.find(catalog, want);
        check(p == 2, "returned at a new position, found by its serial");
        check(w.onList(true, true, catalog.needsPermission(catalog.resolve(p))) == OutputReturn.Waiting.Step.ASK, "returned, not allowed yet: ask");
        check(w.onList(true, true, true) == OutputReturn.Waiting.Step.NOTHING && w.awaited() == want, "after a Deny: not asked again, still waited for (red entry)");
        check(w.onList(false, true, false) == OutputReturn.Waiting.Step.NOTHING, "unplugged again");
        check(w.onList(true, true, true) == OutputReturn.Waiting.Step.ASK, "the next replug asks once more");
        usb.permission = true;
        check(w.onList(true, true, catalog.needsPermission(catalog.resolve(p))) == OutputReturn.Waiting.Step.TAKE_BACK, "allowed: taken back");
        w.end();
        check(w.awaited() == null && w.onList(true, true, false) == OutputReturn.Waiting.Step.NOTHING, "taken back: the waiting is over");
    }

    /** what ends the waiting (the red entry's lifetime). */
    static void testWaitingLifetime() {
        OutputReturn dev = new OutputReturn(false, "Keyboard", "");
        OutputReturn.Waiting w = new OutputReturn.Waiting();
        check(w.onList(true, true, false) == OutputReturn.Waiting.Step.NOTHING, "nothing waited for: nothing happens");
        w.unplugged(null);
        check(w.awaited() == null, "the built-in synth or the companion (no identity) is never waited for");
        w.unplugged(dev);
        check(w.onList(false, true, false) == OutputReturn.Waiting.Step.NOTHING && w.awaited() == dev, "Stop / end of song: still waited for (the state does not matter)");
        check(w.onList(true, true, false) == OutputReturn.Waiting.Step.TAKE_BACK, "returned while stopped: taken back (Android-MIDI mode needs no permission)");
        check(w.onList(true, false, false) == OutputReturn.Waiting.Step.ENDED && w.awaited() == null, "another output selected: the waiting ends, nothing taken back");
        w.unplugged(dev);
        w.userPicked();
        check(w.awaited() == null, "a pick of the user ends the waiting");
    }

    /** PlayerHost keeps the waiting across Stop and lets no plugged-in device take over while waiting. */
    static void testHostSource(String path) throws java.io.IOException {
        String src = new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get(path)), java.nio.charset.StandardCharsets.UTF_8);
        int stop = src.indexOf("void stop() {");
        int stopEnd = src.indexOf("bridge.stop();", stop);
        int svc = src.indexOf("void stopFromService() {");
        int svcEnd = src.indexOf("bridge.stop();", svc);
        check(stop > 0 && stopEnd > stop && !src.substring(stop, stopEnd).contains("unplugWait.") && !src.substring(stop, stopEnd).contains("returnTo "),
            "Stop does not end the waiting");
        check(svc > 0 && svcEnd > svc && !src.substring(svc, svcEnd).contains("unplugWait.") && !src.substring(svc, svcEnd).contains("returnTo "),
            "the notification's Stop does not end the waiting");
        check(!src.contains("STATE_STOPPED) returnTo = null") && !java.util.regex.Pattern.compile("\\breturnTo\\b").matcher(src).find(), "the end of the song does not end the waiting");
        int auto = src.indexOf("private void autoSelectNewUsb() {");
        int guard = src.indexOf("if (unplugWait.awaited() != null) return;", auto);
        int select = src.indexOf("bridge.selectOutput(p);", auto);
        check(auto > 0 && guard > auto && select > guard, "a newly plugged USB device does not take over while a device is waited for");
        check(src.contains("unplugWait.unplugged(selectedId);   // P18-ANDUNPLUG3: unplugged while stopped"), "an unplug while stopped is waited for too");
    }

    public static void main(String[] args) throws Exception {
        testMatching();
        testFind();
        testBridgeAnswer();
        testVanishAndReturn();
        testWaitingLifetime();
        if (args.length > 0) testHostSource(args[0]);
        else check(false, "the PlayerHost.java path is passed (source checks)");
        System.out.println("OutputReturnHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}

package org.midibottleneck.player;

import org.midibottleneck.hosttest.BusyPc;
import org.midibottleneck.core.route.BluetoothLinks;
import org.midibottleneck.core.route.BluetoothMidiPlan;
import org.midibottleneck.core.route.DeviceSlot;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

/**
 * Bluetooth MIDI with the fewest permissions (project decision). Design note tests 1 to 6:
 *  1. the version plan: every Android version 6 to 16 in each build has a way, and none needs a permission box;
 *  2. the manifests: no Bluetooth or location permission in the main build; the 6+ build only "Bluetooth" up to API 25;
 *  3. the connection holder: connect, refusal, no answer, late answer, Disconnect, retries and giving up;
 *  6. the sources: no pairing, no scanning, no paired list or device name outside the Android 6-7 path, no permission request.
 * Arguments: the android folder (v2/android).
 */
public final class BluetoothHostTest {
    static void check(boolean ok, String what) { BusyPc.check(ok, what); }
    static void timed(boolean ok, String what) { BusyPc.timed(ok, what); }

    public static void main(String[] args) throws Exception {
        File android = new File(args.length > 0 ? args[0] : ".");
        versionPlan();
        identities();
        manifests(android);
        BusyPc.start();
        BusyPc.steadyIfFailed("holder", BluetoothHostTest::holder);
        androidAttempt();
        endAfterSilence();
        identityReturn();
        texts();
        bleFix();
        sources(android);
        int code = BusyPc.summary("BluetoothHostTest");
        if (code != 0) System.exit(code);
    }

    // ---------------------------------------------------------------- 1. the version plan

    static void versionPlan() {
        for (int sdk = 23; sdk <= 36; sdk++) {
            for (int flavor = 0; flavor < 2; flavor++) {
                boolean android6 = flavor == 1;
                int minSdk = android6 ? 23 : 29;
                if (sdk < minSdk) continue;
                boolean pairedPermission = android6 && sdk <= 25;   // the 6+ manifest declares BLUETOOTH with maxSdkVersion 25
                boolean pickerFeature = sdk >= 26;                   // a normal phone of that version has the picker
                BluetoothMidiPlan.Way way = BluetoothMidiPlan.way(sdk, pickerFeature, pairedPermission);
                String where = (android6 ? "6+ build" : "main build") + ", API " + sdk;
                check(way != BluetoothMidiPlan.Way.NONE, where + ": a way to connect exists (" + way + ")");
                check(sdk >= 26 ? way == BluetoothMidiPlan.Way.PICKER : way == BluetoothMidiPlan.Way.PAIRED_LIST,
                    where + ": the picker from Android 8, the paired list on 6 and 7 (" + way + ")");
                String permission = BluetoothMidiPlan.permissionFor(way, sdk);
                check(!BluetoothMidiPlan.showsBox(permission), where + ": no permission box (" + permission + ")");
                if (way == BluetoothMidiPlan.Way.PICKER) check(permission.isEmpty(), where + ": the picker needs no permission at all");
            }
        }
        // a phone without the picker: no way in the player (another app connects the device); never a permission
        check(BluetoothMidiPlan.way(30, false, false) == BluetoothMidiPlan.Way.NONE, "no picker on the phone: NONE");
        check(BluetoothMidiPlan.way(24, true, false) == BluetoothMidiPlan.Way.NONE, "Android 7 without the declared permission: NONE (never a box)");
        check(BluetoothMidiPlan.way(26, true, true) == BluetoothMidiPlan.Way.PICKER, "Android 8: the picker even where the permission would be declared");
        check(BluetoothMidiPlan.showsBox("android.permission.ACCESS_FINE_LOCATION"), "location shows a box");
        check(BluetoothMidiPlan.showsBox("android.permission.BLUETOOTH_CONNECT"), "Nearby devices shows a box");
        check(!BluetoothMidiPlan.showsBox("android.permission.BLUETOOTH"), "the old Bluetooth permission shows none");
        check(BluetoothMidiPlan.CONNECT_TIMEOUT_SECONDS == 15, "the Bluetooth wait is 15 seconds");

        // Android 8.0 to 10's picker compares a service filter with BluetoothDevice.getUuids() (null for a Bluetooth
        // LE device never paired: Android 8-9 crash their picker, seen on the G6; Android 10 never lists it); Android 11+
        // compares with the advertisement. The service filter is used from Android 11 only.
        for (int sdk = 26; sdk <= 29; sdk++) check(!BluetoothMidiPlan.pickerFiltersByService(sdk), "API " + sdk + ": the picker gets no service filter");
        for (int sdk = 30; sdk <= 36; sdk++) check(BluetoothMidiPlan.pickerFiltersByService(sdk), "API " + sdk + ": the picker filters by the MIDI service");
    }

    static void identities() {
        String id = BluetoothMidiPlan.identity("a1:b2:c3:d4:e5:f6");
        check(id.equals("bt-A1B2C3D4E5F6"), "identity from an address: " + id);
        check(id.indexOf(':') < 0, "a Bluetooth identity has no colon (never read as vendor:product:serial)");
        check(BluetoothMidiPlan.addressOf(id).equals("A1:B2:C3:D4:E5:F6"), "the address back from the identity");
        check(BluetoothMidiPlan.identity("").isEmpty() && BluetoothMidiPlan.identity(null).isEmpty()
            && BluetoothMidiPlan.identity("12:34").isEmpty() && BluetoothMidiPlan.identity("zz:b2:c3:d4:e5:f6").isEmpty(), "bad addresses give no identity");
        check(!BluetoothMidiPlan.isBluetoothIdentity("0582:0011:ABC") && BluetoothMidiPlan.isBluetoothIdentity(id), "USB identities are not Bluetooth ones");
        check(BluetoothMidiPlan.entryName("FM-1_BLE").equals("FM-1_BLE (Bluetooth)"), "entry name");
        check(BluetoothMidiPlan.entryName("FM-1_BLE (Bluetooth)").equals("FM-1_BLE (Bluetooth)"), "entry name is not doubled");
        check(BluetoothMidiPlan.entryName(" ").equals("Bluetooth MIDI device (Bluetooth)"), "an unnamed device still has a plain entry");
        check(BluetoothMidiPlan.isEntry("FM-1_BLE (Bluetooth)") && BluetoothMidiPlan.isEntry("X (Bluetooth) - port 2")
            && !BluetoothMidiPlan.isEntry("FM-1 (direct USB)") && !BluetoothMidiPlan.isEntry("FM-1"), "Bluetooth entries are recognised");
        check(BluetoothMidiPlan.deviceName("FM-1_BLE (Bluetooth)").equals("FM-1_BLE"), "device name of an entry");
    }

    // ---------------------------------------------------------------- 2. the manifests

    static String read(File f) throws Exception { return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8); }

    /** The uses-permission lines of a manifest (comments removed). */
    static List<String> permissions(String manifest) {
        String text = manifest.replaceAll("(?s)<!--.*?-->", "");
        List<String> out = new ArrayList<String>();
        int at = 0;
        while ((at = text.indexOf("<uses-permission", at)) >= 0) {
            int end = text.indexOf(">", at);
            out.add(text.substring(at, end + 1));
            at = end;
        }
        return out;
    }

    static boolean bluetoothOrLocation(String line) {
        String u = line.toUpperCase(java.util.Locale.ROOT);
        return u.contains("BLUETOOTH") || u.contains("LOCATION") || u.contains("NEARBY_WIFI");
    }

    static void manifests(File android) throws Exception {
        File[] mainBuild = {
            new File(android, "player/src/main/AndroidManifest.xml"),
            new File(android, "core/src/main/AndroidManifest.xml"),
            new File(android, "player/src/debug/AndroidManifest.xml"),
            new File(android, "player/src/modern/AndroidManifest.xml"),
        };
        for (File f : mainBuild) {
            if (!f.exists()) continue;
            for (String p : permissions(read(f))) check(!bluetoothOrLocation(p), f.getPath() + ": no Bluetooth or location permission: " + p);
        }
        File six = new File(android, "player/src/android6/AndroidManifest.xml");
        check(six.exists(), "the Android 6+ build has its own manifest");
        List<String> sixPerms = permissions(read(six));
        int bt = 0;
        for (String p : sixPerms) {
            if (!bluetoothOrLocation(p)) continue;
            bt++;
            check(p.contains("\"android.permission.BLUETOOTH\"") && p.contains("android:maxSdkVersion=\"25\""),
                "6+ build: only BLUETOOTH, only up to API 25: " + p);
        }
        check(bt == 1, "6+ build: exactly one Bluetooth permission (" + bt + ")");
        String core = read(new File(android, "core/src/main/AndroidManifest.xml")).replaceAll("(?s)<!--.*?-->", "");
        check(core.matches("(?s).*<uses-feature android:name=\"android.software.companion_device_setup\" android:required=\"false\" />.*"),
            "the picker is an optional feature");
        check(core.matches("(?s).*<uses-feature android:name=\"android.hardware.bluetooth_le\" android:required=\"false\" />.*"),
            "Bluetooth LE is an optional feature");
    }

    // ---------------------------------------------------------------- 3. the connection holder

    static final class Dev {
        final String address;
        int closed;
        Dev(String address) { this.address = address; }
    }

    /** A fake of Android's Bluetooth MIDI service: answers at once, late, never, or with nothing. */
    static final class FakeService implements BluetoothLinks.Opener<Dev> {
        enum Mode { DEVICE, NOTHING, NEVER, LATE, NOT_STARTED }
        boolean on = true;   // Bluetooth on
        @Override public boolean bluetoothOn() { return on; }
        Mode mode = Mode.DEVICE;
        int starts;
        DeviceSlot.OpenAttempt<Dev> lastAttempt;
        final List<Dev> made = new ArrayList<Dev>();
        @Override public boolean start(String address, DeviceSlot.OpenAttempt<Dev> attempt) {
            starts++;
            lastAttempt = attempt;
            switch (mode) {
                case DEVICE: { Dev d = new Dev(address); made.add(d); attempt.deliver(d); return true; }
                case NOTHING: attempt.deliver(null); return true;
                case NEVER: case LATE: return true;
                default: return false;
            }
        }
        void deliverLate(String address) { Dev d = new Dev(address); made.add(d); lastAttempt.deliver(d); }
    }

    static final DeviceSlot.Closer<Dev> CLOSER = new DeviceSlot.Closer<Dev>() {
        @Override public void close(Dev d) { d.closed++; }
    };

    static int open(List<Dev> devs) { int n = 0; for (Dev d : devs) if (d.closed == 0) n++; return n; }

    /** Bluetooth off = Android is never asked; the zero address; the retry skip; the connect-pending marker. */
    static void bleFix() {
        final String A = "A1:B2:C3:D4:E5:F6";
        FakeService svc = new FakeService();
        BluetoothLinks<Dev> links = new BluetoothLinks<Dev>(svc, CLOSER);
        final List<String> log = new ArrayList<String>();
        links.setGuard(new BluetoothLinks.Guard() {
            @Override public void begin(String address, String name) { log.add("begin " + address + " " + name); }
            @Override public void end(String address) { log.add("end " + address); }
        });
        svc.on = false;   // off, or turning on or off (the Android side answers STATE_ON only)
        check(links.connect(A, "FM1", 100, 0) == BluetoothLinks.Result.BLUETOOTH_OFF, "off: the user's connect is refused");
        check(svc.starts == 0 && log.isEmpty() && !links.isHeld(A) && !links.isConnecting(A), "off: Android not asked, no marker, nothing held");
        check(links.connect("00:00:00:00:00:00", "x", 100, 0) == BluetoothLinks.Result.NOT_STARTED && svc.starts == 0, "the zero address is refused");
        svc.on = true;
        check(links.connect(A, "FM1", 100, 0) == BluetoothLinks.Result.CONNECTED && svc.starts == 1, "on: connects");
        check(log.size() == 2 && log.get(0).equals("begin " + A + " FM1") && log.get(1).equals("end " + A), "marker written before and cleared after the answer: " + log);
        // retries: a lost device while Bluetooth is off is neither asked nor counted as failed; it goes on when Bluetooth is back
        links.lose(A, 1000);
        check(links.isRetrying(A) && links.retriesDue(4000).contains(A), "lost: a retry is due");
        svc.on = false;
        check(links.connect(A, "", 100, 4000) == BluetoothLinks.Result.BLUETOOTH_OFF && svc.starts == 1, "off: the retry is skipped, Android not asked");
        check(links.isRetrying(A) && links.retriesDue(4001).contains(A), "off: still due at once (not counted as failed)");
        svc.on = true;
        check(links.connect(A, "", 100, 5000) == BluetoothLinks.Result.CONNECTED && svc.starts == 2, "on again: the retry goes through inside the window");
        // a refused connect and a failed start also clear the marker
        svc = new FakeService();
        links = new BluetoothLinks<Dev>(svc, CLOSER);
        log.clear();
        links.setGuard(new BluetoothLinks.Guard() {
            @Override public void begin(String address, String name) { log.add("begin"); }
            @Override public void end(String address) { log.add("end"); }
        });
        svc.mode = FakeService.Mode.NOT_STARTED;
        links.connect(A, "", 100, 0);
        check(log.size() == 2 && log.get(1).equals("end"), "marker cleared when the start fails");
        svc.mode = FakeService.Mode.NEVER;
        log.clear();
        check(links.connect(A, "", 60, 0) == BluetoothLinks.Result.NO_ANSWER && log.size() == 2, "marker cleared when the wait ends");

        // the marker store: written, cleared; found at the next start after a restart; stale ones and other devices
        final String[] cell = new String[1];
        BluetoothPending p = new BluetoothPending(new BluetoothPending.Store() {
            @Override public String get() { return cell[0]; }
            @Override public void put(String v) { cell[0] = v; }
            @Override public void clear() { cell[0] = null; }
        });
        p.begin(A, "FM1 Community_BLE (Bluetooth)", 100000);
        check(cell[0] != null, "marker written");
        p.end("11:22:33:44:55:66");
        check(cell[0] != null, "another device's end leaves the marker");
        p.end(A.toLowerCase());
        check(cell[0] == null && p.takeRestartMessage(200000) == null, "answered: no marker, nothing at start");
        p.begin(A, "FM1 Community_BLE", 100000);
        String msg = p.takeRestartMessage(160000);
        check(msg != null && msg.startsWith("Android restarted while connecting to FM1 Community_BLE.") && msg.contains("Make sure Bluetooth is on")
            && msg.contains("forget the device in Android's Bluetooth settings and pair it again."), "restart: the plain message: " + msg);
        plain(msg, "restart message");
        check(cell[0] == null && p.takeRestartMessage(160001) == null, "the marker is cleared: the message comes once");
        p.begin(A, "FM1", 100000);
        check(p.takeRestartMessage(100000 + BluetoothPending.FRESH_MS + 1) == null && cell[0] == null, "an old marker is cleared silently");
        p.begin(A, "FM1", 5000000);
        check(p.takeRestartMessage(30000) != null, "a marker from before a reboot (clock restarted) is reported");
        cell[0] = "garbage";
        check(p.takeRestartMessage(1) == null && cell[0] == null, "an unreadable marker is cleared");
        check(BluetoothTexts.BLUETOOTH_OFF.equals("Bluetooth is off. Turn it on, then choose the device again."), "off note");
        plain(BluetoothTexts.BLUETOOTH_OFF, "off note");
        check(BluetoothTexts.connectFailed("FM1", BluetoothLinks.Result.BLUETOOTH_OFF).equals(BluetoothTexts.BLUETOOTH_OFF), "off: the box text is the note");
        // the Output list entries while Bluetooth is off: kept, with the suffix; the same device behind them
        java.util.List<BluetoothTexts.Known> kn = BluetoothTexts.remember(new ArrayList<BluetoothTexts.Known>(), new BluetoothTexts.Known(A, "FM1 Community_BLE"));
        java.util.List<String> onList = BluetoothTexts.actions(kn, new java.util.HashSet<String>(), true, true);
        java.util.List<String> offList = BluetoothTexts.actions(kn, new java.util.HashSet<String>(), true, false);
        check(onList.size() == 2 && offList.size() == 2 && !BluetoothTexts.isOffEntry(onList.get(0)), "on: the entries as before");
        check(offList.get(0).equals(onList.get(0) + " (Bluetooth is off)") && offList.get(1).equals(onList.get(1) + " (Bluetooth is off)"), "off: both entries kept, with (Bluetooth is off) after them");
        check(BluetoothTexts.knownFor(offList.get(0), kn) != null && BluetoothTexts.knownFor(offList.get(1), kn) == null && BluetoothTexts.withoutOff(offList.get(0)).equals(onList.get(0)),
            "off: the entry still names its device");
        check(BluetoothTexts.actions(kn, new java.util.HashSet<String>(), false, false).isEmpty(), "no Bluetooth on the phone: no entries");
    }

    static void holder() {
        final String A = "A1:B2:C3:D4:E5:F6";
        FakeService svc = new FakeService();
        BluetoothLinks<Dev> links = new BluetoothLinks<Dev>(svc, CLOSER);

        // connect
        check(links.connect(A, "FM-1_BLE", 200, 0) == BluetoothLinks.Result.CONNECTED, "connect: connected");
        check(links.isHeld(A) && links.isHeld("a1:b2:c3:d4:e5:f6"), "held (any letter case)");
        check(links.nameOf(A).equals("FM-1_BLE"), "the name is kept");
        check(links.connect(A, "FM-1_BLE", 200, 0) == BluetoothLinks.Result.ALREADY && svc.starts == 1, "a second connect does not open again");
        check(!links.anyRetrying() && links.retriesDue(0).isEmpty(), "nothing to retry while connected");

        // Disconnect: closed once, never retried
        links.disconnect(A);
        check(!links.isHeld(A) && open(svc.made) == 0 && svc.made.get(0).closed == 1, "Disconnect closes the device once");
        check(!links.lost(A, 1000) && links.retriesDue(100000).isEmpty(), "after Disconnect a loss is not retried");

        // refusal and no answer: no device kept, no retries (only a lost connection is retried)
        svc.mode = FakeService.Mode.NOTHING;
        check(links.connect(A, "", 200, 0) == BluetoothLinks.Result.REFUSED && !links.isHeld(A), "refused: nothing held");
        svc.mode = FakeService.Mode.NEVER;
        long t0 = System.nanoTime();
        check(links.connect(A, "", 100, 0) == BluetoothLinks.Result.NO_ANSWER, "no answer within the wait");
        timed((System.nanoTime() - t0) / 1000000 < 1000, "the wait of 100 ms is bounded");
        check(!links.anyRetrying(), "a failed connect by the user is not retried by itself");
        svc.mode = FakeService.Mode.NOT_STARTED;
        check(links.connect(A, "", 100, 0) == BluetoothLinks.Result.NOT_STARTED, "not started (no Bluetooth)");
        check(links.connect("", "", 100, 0) == BluetoothLinks.Result.NOT_STARTED, "no address: not started");

        // late answer: closed at once, never held
        svc.mode = FakeService.Mode.LATE;
        check(links.connect(A, "", 50, 0) == BluetoothLinks.Result.NO_ANSWER, "late: the wait ends first");
        svc.deliverLate(A);
        Dev late = svc.made.get(svc.made.size() - 1);
        check(late.closed == 1 && !links.isHeld(A), "a device connected later than the wait is closed at once");

        // Disconnect while connecting: the device that then arrives is closed, the result says so
        final FakeService slow = new FakeService();
        slow.mode = FakeService.Mode.NEVER;
        final BluetoothLinks<Dev> l2 = new BluetoothLinks<Dev>(slow, CLOSER);
        final BluetoothLinks.Result[] r = new BluetoothLinks.Result[1];
        Thread th = new Thread(new Runnable() { @Override public void run() { r[0] = l2.connect(A, "", 2000, 0); } });
        th.start();
        for (int i = 0; i < 200 && !l2.isConnecting(A); i++) sleep(5);
        check(l2.isConnecting(A), "connecting is visible");
        check(l2.connect(A, "", 50, 0) == BluetoothLinks.Result.BUSY, "a second connect while connecting: busy");
        l2.disconnect(A);
        slow.deliverLate(A);
        join(th);
        check(r[0] == BluetoothLinks.Result.ENDED || r[0] == BluetoothLinks.Result.NO_ANSWER, "Disconnect while connecting ends it (" + r[0] + ")");
        check(!l2.isHeld(A) && open(slow.made) == 0, "nothing is held after Disconnect while connecting");

        // lost: retries every few seconds, back on success
        svc.mode = FakeService.Mode.DEVICE;
        check(links.connect(A, "FM-1_BLE", 200, -60000) == BluetoothLinks.Result.CONNECTED, "connected again");
        int before = svc.made.size();
        check(links.lose(A, 10000) == BluetoothLinks.Loss.LOST, "a lost connection (connected long before) starts retries");
        check(svc.made.get(before - 1).closed == 1, "the lost device is closed (no leak)");
        check(links.isRetrying(A) && links.anyRetrying(), "retrying");
        check(links.retriesDue(10000 + BluetoothLinks.RETRY_FIRST_MS - 1).isEmpty(), "not before the first retry time");
        check(links.retriesDue(10000 + BluetoothLinks.RETRY_FIRST_MS).size() == 1, "first retry after " + BluetoothLinks.RETRY_FIRST_MS + " ms");
        svc.mode = FakeService.Mode.NOTHING;
        check(links.connect(A, "", 100, 12000) == BluetoothLinks.Result.REFUSED, "retry: still away");
        links.retryFailed(A, 12000);
        check(links.retriesDue(12000 + BluetoothLinks.RETRY_EVERY_MS - 1).isEmpty()
            && links.retriesDue(12000 + BluetoothLinks.RETRY_EVERY_MS).size() == 1, "next retry " + BluetoothLinks.RETRY_EVERY_MS + " ms later");
        svc.mode = FakeService.Mode.DEVICE;
        // Android hands the device back as soon as its attempt starts, so "connected" is not yet "back"
        check(links.connect(A, "", 100, 17000) == BluetoothLinks.Result.CONNECTED && links.isRetrying(A) && links.isHeld(A),
            "a retry's device: held, still counted as retrying while Android's attempt runs");
        check(links.retriesDue(17000 + BluetoothLinks.ATTEMPT_MS - 1).isEmpty() && links.isRetrying(A), "no second connect while it is held");
        check(links.retriesDue(17000 + BluetoothLinks.ATTEMPT_MS).isEmpty() && !links.isRetrying(A) && !links.anyRetrying(),
            "back: retries stop once it stayed longer than Android's attempt");

        // giving up after the limit, reported once
        check(links.lose(A, 100000) == BluetoothLinks.Loss.LOST, "lost again (long after it was back)");
        check(links.retriesDue(100000 + BluetoothLinks.GIVE_UP_AFTER_MS).isEmpty(), "no retry at the limit");
        check(links.givenUp(100000 + BluetoothLinks.GIVE_UP_AFTER_MS - 1).isEmpty(), "not given up before the limit");
        check(links.givenUp(100000 + BluetoothLinks.GIVE_UP_AFTER_MS).size() == 1, "given up at the limit");
        check(links.givenUp(100000 + BluetoothLinks.GIVE_UP_AFTER_MS + 1).isEmpty() && !links.anyRetrying(), "given up only once, then no more retries");

        // Disconnect during retries: retries stop
        check(links.connect(A, "", 100, 300000) == BluetoothLinks.Result.CONNECTED, "connected (choose it again)");
        links.lost(A, 400000);
        links.disconnect(A);
        check(!links.anyRetrying() && links.retriesDue(500000).isEmpty(), "Disconnect stops the retries");

        // a loss of a device the player never connected (another app's): nothing to retry
        check(!links.lost("11:22:33:44:55:66", 0) && !links.anyRetrying(), "another app's device is not retried");

        // the app ends: everything closed
        check(links.connect(A, "", 100, 600000) == BluetoothLinks.Result.CONNECTED, "connected for the end test");
        links.disconnectAll();
        check(open(svc.made) == 0 && links.held().isEmpty(), "every connection is closed at the end");
    }

    static void sleep(long ms) { try { Thread.sleep(ms); } catch (InterruptedException e) { Thread.currentThread().interrupt(); } }
    static void join(Thread t) { try { t.join(5000); } catch (InterruptedException e) { Thread.currentThread().interrupt(); } }

    // ---------------------------------------------------------------- 3b. what Android's answer really means

    /**
     * Android's own source (MidiService.openBluetoothDevice, BluetoothMidiService.addBluetoothDevice, BluetoothMidiDevice,
     * Android 6 to 16): the device is handed back and listed as soon as Android STARTS its one connection attempt
     * (connectGatt without automatic reconnection), and removed when that attempt fails about 30 seconds later. The fake
     * below does the same: every connect answers with a device; while the device is off, the device is removed 30 s later.
     * On the merged code a retry's device counted as "back", so the 3-minute limit restarted after every attempt and was
     * never reached (and the player said the device was back while it was off).
     */
    static void androidAttempt() {
        final String A = "A1:B2:C3:D4:E5:F6";
        final long ANDROID_GIVES_UP = 30000;
        FakeService android = new FakeService();
        BluetoothLinks<Dev> links = new BluetoothLinks<Dev>(android, CLOSER);

        // switched off mid-song and left off for 5 minutes: the player's one-second tick, as PlayerHost runs it
        check(links.connect(A, "FM-1_BLE", 200, 0) == BluetoothLinks.Result.CONNECTED, "attempt: connected");
        long lostAt = 100000;
        check(links.lose(A, lostAt) == BluetoothLinks.Loss.LOST, "attempt: switched off: lost");
        int attempts = 0, gave = 0, failedAttempts = 0;
        long gaveAt = -1, removeAt = -1;
        boolean countedBack = false;
        for (long now = lostAt; now <= lostAt + 5 * 60 * 1000; now += 1000) {
            List<String> g = links.givenUp(now);
            if (!g.isEmpty() && gaveAt < 0) gaveAt = now;
            gave += g.size();
            if (removeAt >= 0 && now >= removeAt) {
                if (links.lose(A, now) == BluetoothLinks.Loss.ATTEMPT_FAILED) failedAttempts++;
                removeAt = -1;
            }
            for (String a : links.retriesDue(now)) {
                BluetoothLinks.Result r = links.connect(a, "", 100, now);
                if (r == BluetoothLinks.Result.CONNECTED) { attempts++; removeAt = now + ANDROID_GIVES_UP; }
                else links.retryFailed(a, now);
            }
            if (gave == 0 && !links.isRetrying(A)) countedBack = true;
        }
        check(attempts >= 4 && failedAttempts == attempts, "attempt: retried while off, each attempt failed (" + attempts + ", " + failedAttempts + ")");
        check(!countedBack, "attempt: a device that stays off is never counted as back");
        check(gave == 1, "attempt: given up exactly once (" + gave + ")");
        check(gaveAt >= lostAt + BluetoothLinks.GIVE_UP_AFTER_MS && gaveAt <= lostAt + BluetoothLinks.GIVE_UP_AFTER_MS + ANDROID_GIVES_UP + 2000,
            "attempt: given up about 3 minutes after the loss (" + (gaveAt - lostAt) + " ms)");
        check(!links.isHeld(A) && !links.anyRetrying() && open(android.made) == 0, "attempt: nothing held or retried afterwards");
        int starts = android.starts;
        check(links.connect(A, "", 100, 500000) == BluetoothLinks.Result.CONNECTED && android.starts == starts + 1,
            "attempt: the Output list's Connect entry asks Android again afterwards");

        // the user's own connect to a device that is off: Android says "here it is", then removes it 30 s later
        check(links.lose(A, 500000 + ANDROID_GIVES_UP) == BluetoothLinks.Loss.NOT_REACHED, "attempt: the user's connect never got through");
        check(links.isRetrying(A) && !links.isHeld(A), "attempt: retried from then on, nothing held");
        check(links.givenUp(500000 + BluetoothLinks.GIVE_UP_AFTER_MS - 1).isEmpty()
            && links.givenUp(500000 + BluetoothLinks.GIVE_UP_AFTER_MS).size() == 1, "attempt: the limit counts from the user's connect");

        // the device comes back during a retry's attempt: no removal; back once it stayed past Android's attempt
        check(links.connect(A, "", 100, 900000) == BluetoothLinks.Result.CONNECTED, "attempt: connected again");
        check(links.lose(A, 1000000) == BluetoothLinks.Loss.LOST, "attempt: lost again");
        check(links.retriesDue(1000000 + BluetoothLinks.RETRY_FIRST_MS).size() == 1
            && links.connect(A, "", 100, 1002000) == BluetoothLinks.Result.CONNECTED, "attempt: retried");
        check(links.givenUp(1002000 + BluetoothLinks.ATTEMPT_MS - 1).isEmpty() && links.isRetrying(A), "attempt: not back before Android's attempt time");
        check(links.givenUp(1002000 + BluetoothLinks.ATTEMPT_MS).isEmpty() && !links.isRetrying(A) && links.isHeld(A),
            "attempt: back once it stayed longer than Android's attempt");
        check(links.givenUp(1000000 + BluetoothLinks.GIVE_UP_AFTER_MS + 1).isEmpty(), "attempt: a device that is back is never given up");
        check(links.lose(A, 1300000) == BluetoothLinks.Loss.LOST, "attempt: a later loss is a new loss");
        links.disconnectAll();
    }

    // ---------------------------------------------------------------- 3c. Disconnect lets the silence through

    /**
     * Android's source: when the last holder of a Bluetooth MIDI device lets go, Android closes the device at once
     * (MidiService closes the device server; BluetoothMidiDevice.close closes its queue and the Bluetooth link), dropping
     * what was still queued, such as the all-notes-off the output sent when Disconnect made it None. So Disconnect keeps the
     * connection until the output's close plus a short wait ({@link BluetoothLinks#DRAIN_MS}), and never retries it.
     */
    static void endAfterSilence() {
        final String A = "A1:B2:C3:D4:E5:F6";
        FakeService svc = new FakeService();
        BluetoothLinks<Dev> links = new BluetoothLinks<Dev>(svc, CLOSER);
        check(links.connect(A, "FM-1_BLE", 200, 0) == BluetoothLinks.Result.CONNECTED, "end: connected");
        long tok = links.endSoon(A);
        check(tok >= 0 && links.isHeld(A) && open(svc.made) == 1, "end: Disconnect keeps the connection a moment (the silence still reaches the device)");
        check(!links.anyRetrying() && links.retriesDue(1000000).isEmpty(), "end: never retried");
        check(links.finishEnd(A, tok) && !links.isHeld(A) && open(svc.made) == 0, "end: then closed");
        check(!links.finishEnd(A, tok), "end: closed only once");
        check(BluetoothLinks.DRAIN_MS >= 1000 && BluetoothLinks.DRAIN_MS <= 3000, "end: the wait is short and bounded");

        // chosen again from the list during the wait: kept, not opened twice, the late end does nothing
        check(links.connect(A, "", 200, 0) == BluetoothLinks.Result.CONNECTED, "end: connected again");
        int starts = svc.starts;
        tok = links.endSoon(A);
        check(links.connect(A, "", 200, 0) == BluetoothLinks.Result.ALREADY && svc.starts == starts, "end: chosen again during the wait: kept");
        check(!links.finishEnd(A, tok) && links.isHeld(A), "end: the late end does not close a device chosen again");

        // it became the output again (the player cancels the end): kept and retried again after a loss
        tok = links.endSoon(A);
        links.cancelEnd(A, tok);
        check(!links.finishEnd(A, tok) && links.isHeld(A), "end: cancelled: kept");
        check(links.lose(A, 1000000) == BluetoothLinks.Loss.LOST, "end: cancelled: a later loss is retried again");
        links.disconnect(A);

        // a removal during the wait: closed, not retried
        check(links.connect(A, "", 200, 2000000) == BluetoothLinks.Result.CONNECTED, "end: connected for the removal case");
        tok = links.endSoon(A);
        check(links.lose(A, 2000500) == BluetoothLinks.Loss.IGNORED && !links.isHeld(A) && !links.anyRetrying(), "end: removed during the wait: not retried");
        check(!links.finishEnd(A, tok) || !links.isHeld(A), "end: nothing left to close");

        // nothing held: nothing to finish
        check(links.endSoon("11:22:33:44:55:66") == -1 && !links.finishEnd("11:22:33:44:55:66", -1), "end: nothing held: nothing to finish");
        check(open(svc.made) == 0, "end: every device closed");
    }

    // ---------------------------------------------------------------- 4. identity: the unplugged Bluetooth output comes back

    /** Android's MIDI service route as the catalog sees it: names and identities (USB entries have none here, Bluetooth "bt-..."). */
    static final class ServiceLike implements org.midibottleneck.core.route.MidiRoute {
        final boolean direct;
        String[] names;
        String[] ids;
        ServiceLike(boolean direct, String[] names, String[] ids) { this.direct = direct; this.names = names; this.ids = ids; }
        @Override public String name() { return direct ? "Direct" : "Service"; }
        @Override public boolean isAvailable() { return true; }
        @Override public boolean isDirectUsb() { return direct; }
        @Override public String[] listDevices() { return names.clone(); }
        @Override public String open(int index) { return null; }
        @Override public void close() {}
        @Override public boolean isOpen() { return false; }
        @Override public boolean sendShort(int packed) { return false; }
        @Override public boolean sendLong(byte[] d, int o, int l) { return false; }
        @Override public void beginBatch() {}
        @Override public void endBatch() {}
        @Override public void panic() {}
        @Override public String deviceIdentity(String deviceName) {
            for (int i = 0; i < names.length; i++) if (names[i].equals(deviceName)) return ids[i];
            return "";
        }
    }

    static void identityReturn() {
        String bt = BluetoothMidiPlan.identity("A1:B2:C3:D4:E5:F6");
        String otherBt = BluetoothMidiPlan.identity("A1:B2:C3:D4:E5:F7");
        OutputReturn fm1bt = new OutputReturn(false, "FM-1_BLE (Bluetooth)", bt);
        check(fm1bt.matches(false, "FM-1_BLE (Bluetooth)", bt), "the same Bluetooth device (address) matches");
        check(!fm1bt.matches(false, "FM-1_BLE (Bluetooth)", otherBt), "another device with the same name (another address) does not");
        check(!fm1bt.matches(true, "FM-1 (direct USB)", "2e3c:5750:"), "the direct USB FM-1 is not the Bluetooth FM-1");
        check(!fm1bt.matches(false, "FM-1", ""), "the FM-1 through Android's USB entry is not the Bluetooth FM-1");
        check(!fm1bt.matches(false, "FM-1_BLE (Bluetooth)", "2e3c:5750:"), "a USB identity never equals a Bluetooth one");
        check(!OutputReturn.hardwareMatches(bt, "2e3c:5750:ABC") && !OutputReturn.hardwareMatches("2e3c:5750:ABC", bt), "both ways");
        OutputReturn usb = new OutputReturn(true, "FM-1 (direct USB)", "2e3c:5750:");
        check(!usb.matches(false, "FM-1_BLE (Bluetooth)", bt), "the direct USB FM-1 waits for itself, not for the Bluetooth one");

        // a catalog: direct USB route first, then Android's MIDI service route with the USB and the Bluetooth entries
        ServiceLike direct = new ServiceLike(true, new String[] { "FM-1 (direct USB)" }, new String[] { "2e3c:5750:" });
        ServiceLike service = new ServiceLike(false, new String[] { "FM-1", "FM-1_BLE (Bluetooth)" }, new String[] { "", bt });
        RouteCatalog catalog = new RouteCatalog(new org.midibottleneck.core.route.MidiRoute[] { direct, service });
        catalog.list(0);
        catalog.list(1);
        RouteCatalog.Target t = catalog.resolveByName("FM-1_BLE (Bluetooth)");
        check(t != null && catalog.identityOf(t).equals(bt), "the catalog reads the Bluetooth identity");
        OutputReturn who = OutputReturn.of(catalog, t);
        check(who != null && who.hardware.equals(bt) && !who.directUsb, "what is remembered about the Bluetooth output");
        check(OutputReturn.find(catalog, who) == 3, "found again at its own place (" + OutputReturn.find(catalog, who) + ")");

        // the device is gone (switched off): the waiting holds; it comes back with the same address: taken back
        OutputReturn.Waiting w = new OutputReturn.Waiting();
        w.unplugged(who);
        service.names = new String[] { "FM-1" };
        service.ids = new String[] { "" };
        catalog.list(1);
        check(OutputReturn.find(catalog, who) == -1, "while away it is not found (the USB FM-1 is not taken instead)");
        check(w.onList(false, true, false) == OutputReturn.Waiting.Step.NOTHING, "while away: nothing happens");
        service.names = new String[] { "FM-1", "FM-1_BLE (Bluetooth)" };
        service.ids = new String[] { "", otherBt };
        catalog.list(1);
        check(OutputReturn.find(catalog, who) == -1, "another FM-1_BLE (another address) is not taken back");
        service.ids = new String[] { "", bt };
        catalog.list(1);
        int p = OutputReturn.find(catalog, who);
        check(p == 3, "back with the same address: found (" + p + ")");
        check(w.onList(true, true, false) == OutputReturn.Waiting.Step.TAKE_BACK, "back: taken back, no box (Bluetooth needs no permission)");
    }

    // ---------------------------------------------------------------- 5. the notes and entries

    /** A plain sentence: starts with a capital letter or a device name, has no internal code (P19, DD-, B11..), no "null". */
    static void plain(String s, String what) {
        check(s != null && !s.trim().isEmpty(), what + ": not empty");
        if (s == null) return;
        check(!s.contains("null") && !s.matches("(?s).*\\bP1\\d\\b.*") && !s.contains("DD-") && !s.matches("(?s).*\\bB11\\d\\d.*")
            && !s.contains("BluetoothLinks") && !s.contains("Result.") && !s.contains("  "), what + ": no internal code: " + s);
    }

    static void texts() {
        String[] fixed = { BluetoothTexts.CONNECT_ENTRY, BluetoothTexts.DISCONNECT, BluetoothTexts.PAIRED_TITLE, BluetoothTexts.CANCELLED,
            BluetoothTexts.NO_PICKER_TITLE, BluetoothTexts.NO_PICKER, BluetoothTexts.NO_PAIRED_TITLE, BluetoothTexts.NO_PAIRED,
            BluetoothTexts.PICKER_FAILED_TITLE, BluetoothTexts.PICKER_FAILED, BluetoothTexts.CONNECT_FAILED_TITLE };
        for (String s : fixed) plain(s, "fixed text");
        check(BluetoothTexts.CONNECT_ENTRY.equals("Connect a Bluetooth MIDI device..."), "the entry's label (design decision 5)");
        check(BluetoothTexts.NO_PICKER.endsWith(".") && BluetoothTexts.NO_PICKER.contains("another Bluetooth MIDI app"), "no picker: says what to do");
        check(BluetoothTexts.NO_PAIRED.contains("Pair the device in Android's Bluetooth settings first"), "no paired device: says what to do");
        check(BluetoothTexts.PICKER_FAILED.contains("Turn on Bluetooth") && BluetoothTexts.PICKER_FAILED.contains("does not get your location"),
            "picker failed: says what to do and that the player gets no location");
        check(BluetoothTexts.CANCELLED.equals("No Bluetooth device was chosen"), "cancel note");

        // Android's picker reasons (CompanionDeviceManager and its picker activity, Android 13 and newer):
        // "user_rejected" (Cancel, "Don't allow"), "canceled" (a tap outside, the screen locked), "discovery_timeout"
        // (nothing found in 20 seconds); older versions' wording contains "cancel".
        check(BluetoothTexts.pickerClosedByUser("user_rejected") && BluetoothTexts.pickerClosedByUser("canceled")
            && BluetoothTexts.pickerClosedByUser("Cancelled") && BluetoothTexts.pickerClosedByUser(" USER_REJECTED "),
            "picker: the user's own closing shows no failure box");
        check(!BluetoothTexts.pickerClosedByUser("discovery_timeout") && !BluetoothTexts.pickerClosedByUser("internal_error")
            && !BluetoothTexts.pickerClosedByUser("Busy.") && !BluetoothTexts.pickerClosedByUser("") && !BluetoothTexts.pickerClosedByUser(null),
            "picker: real failures still show the box");
        check(BluetoothTexts.pickerFoundNothing("discovery_timeout") && !BluetoothTexts.pickerFoundNothing("internal_error")
            && !BluetoothTexts.pickerFoundNothing(null), "picker: nothing found has its own message");
        plain(BluetoothTexts.PICKER_NOTHING_TITLE, "nothing found title");
        plain(BluetoothTexts.PICKER_NOTHING, "nothing found");
        check(BluetoothTexts.PICKER_NOTHING.contains("try again") && BluetoothTexts.PICKER_NOTHING.contains("switch the device on"),
            "nothing found: says what to do");
        plain(BluetoothTexts.notReached("FM-1_BLE", true), "not reached");
        plain(BluetoothTexts.notReached("FM-1_BLE", false), "not reached, not retried");
        check(BluetoothTexts.notReached("FM-1_BLE (Bluetooth)", true).startsWith("FM-1_BLE did not answer")
            && BluetoothTexts.notReached("FM-1_BLE", true).contains("keeps trying for 3 minutes"), "not reached: says what happens and what to check");
        check(BluetoothTexts.notReached("FM-1_BLE", false).endsWith("then connect it again")
            && !BluetoothTexts.notReached("FM-1_BLE", false).contains("keeps trying"), "not reached, not wanted: says to connect again, promises no retries");

        plain(BluetoothTexts.connecting("FM-1_BLE"), "connecting");
        check(BluetoothTexts.connecting("FM-1_BLE").equals("Connecting to FM-1_BLE..."), "connecting note");
        check(BluetoothTexts.connected("FM-1_BLE (Bluetooth)").equals("FM-1_BLE is connected"), "connected note (entry name without the suffix)");
        check(BluetoothTexts.connecting("").equals("Connecting to the Bluetooth device..."), "an unnamed device");
        plain(BluetoothTexts.connectedAfterStop("FM-1_BLE"), "after stop");
        plain(BluetoothTexts.connectedNoOutput("Keys"), "no output");
        plain(BluetoothTexts.disconnected("FM-1_BLE"), "disconnected");
        plain(BluetoothTexts.gaveUp("FM-1_BLE"), "gave up");
        check(BluetoothTexts.gaveUp("FM-1_BLE").contains("3 minutes") && BluetoothTexts.gaveUp("FM-1_BLE").contains("choose it in the Output list"), "gave up: says what to do");
        for (BluetoothLinks.Result r : BluetoothLinks.Result.values()) {
            if (r == BluetoothLinks.Result.BLUETOOTH_OFF) continue;   // its own text (checked in bleFix)
            String m = BluetoothTexts.connectFailed("FM-1_BLE", r);
            plain(m.replace("\n\n", " "), "failure " + r);
            check(m.contains("try again") && m.contains("\n\nDetails: "), "failure " + r + ": what to do first, details below");
        }
        check(BluetoothTexts.connectFailed("FM-1_BLE", BluetoothLinks.Result.NO_ANSWER).contains("15 seconds"), "the wait in seconds");

        // every tap gets an answer; the failures say that switching the device off and on can help;
        // an empty search is explained
        plain(BluetoothTexts.stillConnecting("FM-1_BLE (Bluetooth)"), "still connecting");
        check(BluetoothTexts.stillConnecting("FM-1_BLE (Bluetooth)").startsWith("Still connecting to FM-1_BLE "), "still connecting: names the device without the suffix");
        plain(BluetoothTexts.connectStopped("FM-1_BLE"), "connect stopped");
        plain(BluetoothTexts.searchWhileRetrying("FM-1_BLE"), "search while retrying");
        check(BluetoothTexts.searchWhileRetrying("FM-1_BLE").contains("comes back by itself"), "search while retrying: says what happens");
        plain(BluetoothTexts.SEARCH_HINT, "search hint");
        plain(BluetoothTexts.NOTHING_CHOSEN, "nothing chosen");
        check(BluetoothTexts.NOTHING_CHOSEN.startsWith(BluetoothTexts.CANCELLED) && BluetoothTexts.NOTHING_CHOSEN.contains("off and on again"),
            "nothing chosen: the cancel note plus the hint");
        check(BluetoothTexts.PICKER_NOTHING.endsWith(BluetoothTexts.SEARCH_HINT), "nothing found: ends with the hint about connected devices");
        for (BluetoothLinks.Result r : new BluetoothLinks.Result[] {BluetoothLinks.Result.NO_ANSWER, BluetoothLinks.Result.REFUSED}) {
            String m = BluetoothTexts.connectFailed("FM-1_BLE", r);
            check(m.substring(0, m.indexOf("\n\nDetails: ")).endsWith(BluetoothTexts.OFF_ON), "failure " + r + ": ends with the off-and-on hint before the details");
        }

        // the entries at the end of the Output list
        java.util.List<BluetoothTexts.Known> known = new ArrayList<BluetoothTexts.Known>();
        known = BluetoothTexts.remember(known, new BluetoothTexts.Known("a1:b2:c3:d4:e5:f6", "FM-1_BLE"));
        known = BluetoothTexts.remember(known, new BluetoothTexts.Known("11:22:33:44:55:66", "Keys|x"));
        check(known.size() == 2 && known.get(0).name.equals("Keys x"), "newest first; a bar in a name cannot break the list");
        known = BluetoothTexts.remember(known, new BluetoothTexts.Known("A1:B2:C3:D4:E5:F6", "FM-1_BLE"));
        check(known.size() == 2 && known.get(0).address.equals("A1:B2:C3:D4:E5:F6"), "a device connected again moves to the front, not twice");
        String stored = BluetoothTexts.encode(known);
        java.util.List<BluetoothTexts.Known> back = BluetoothTexts.decode(stored + "\nbroken line\n|x\nzz|y");
        check(back.size() == 2 && back.get(1).name.equals("Keys x"), "stored and read back; broken lines are skipped");
        for (int i = 0; i < 12; i++) known = BluetoothTexts.remember(known, new BluetoothTexts.Known(String.format("00:00:00:00:00:%02X", i), "D" + i));
        check(known.size() == BluetoothTexts.KNOWN_MAX, "at most " + BluetoothTexts.KNOWN_MAX + " devices are kept");

        java.util.List<BluetoothTexts.Known> two = BluetoothTexts.decode(stored);
        java.util.Set<String> none = new java.util.HashSet<String>();
        java.util.List<String> a = BluetoothTexts.actions(two, none, true);
        check(a.size() == 3 && a.get(0).equals("Connect FM-1_BLE (Bluetooth)") && a.get(2).equals(BluetoothTexts.CONNECT_ENTRY),
            "devices connected before, then the general entry: " + a);
        java.util.Set<String> listed = new java.util.HashSet<String>();
        listed.add(BluetoothMidiPlan.identity("A1:B2:C3:D4:E5:F6"));
        a = BluetoothTexts.actions(two, listed, true);
        check(a.size() == 2 && !a.contains("Connect FM-1_BLE (Bluetooth)"), "a connected (listed) device has no Connect entry");
        check(BluetoothTexts.actions(two, none, false).isEmpty(), "no Bluetooth on the phone: no entries");
        for (String e : BluetoothTexts.actions(two, none, true)) check(BluetoothTexts.isAction(e), "an action entry: " + e);
        check(!BluetoothTexts.isAction("FM-1_BLE (Bluetooth)") && !BluetoothTexts.isAction("None") && !BluetoothTexts.isAction("Connect"),
            "outputs are not actions");
        BluetoothTexts.Known k = BluetoothTexts.knownFor("Connect FM-1_BLE (Bluetooth)", two);
        check(k != null && k.address.equals("A1:B2:C3:D4:E5:F6"), "the device behind a Connect entry");
        check(BluetoothTexts.knownFor(BluetoothTexts.CONNECT_ENTRY, two) == null, "the general entry opens the picker");
    }

    // ---------------------------------------------------------------- 6. the sources

    static void javaFiles(File dir, List<File> out) {
        File[] list = dir.listFiles();
        if (list == null) return;
        for (File f : list) {
            if (f.isDirectory()) javaFiles(f, out);
            else if (f.getName().endsWith(".java")) out.add(f);
        }
    }

    /** The code of a Java file without comments and string contents (so a comment that names a call is not counted). */
    static String code(String s) {
        s = s.replaceAll("(?s)/\\*.*?\\*/", "");
        s = s.replaceAll("//[^\\n]*", "");
        return s;
    }

    static void sources(File android) throws Exception {
        List<File> files = new ArrayList<File>();
        javaFiles(new File(android, "core/src/main/java"), files);
        javaFiles(new File(android, "player/src"), files);
        check(files.size() > 50, "the sources were found (" + files.size() + ")");
        // a tap on a Bluetooth entry is never answered with silence
        String host = code(read(new File(android, "player/src/main/java/org/midibottleneck/player/PlayerHost.java")));
        int connectAt = host.indexOf("void connectBluetooth(");
        String connectBody = connectAt < 0 ? "" : host.substring(connectAt, host.indexOf("void bluetoothConnected(", connectAt));
        check(connectBody.contains("if (bt.isConnecting(address)) {") && connectBody.contains("BluetoothTexts.stillConnecting(name)"),
            "PlayerHost: a second tap while connecting says it is still connecting");
        int resultAt = host.indexOf("private void bluetoothConnected(");
        String resultBody = resultAt < 0 ? "" : host.substring(resultAt, host.indexOf("private int positionOfIdentity(", resultAt));
        check(resultBody.contains("case BUSY:") && resultBody.indexOf("BluetoothTexts.stillConnecting(name)", resultBody.indexOf("case BUSY:")) > 0
            && resultBody.contains("BluetoothTexts.connectStopped(name)"), "PlayerHost: the results BUSY and ENDED leave a note");
        String main = code(read(new File(android, "player/src/main/java/org/midibottleneck/player/MainActivity.java")));
        check(main.contains("host.bluetoothSearchOpening();") && main.contains("host.note(BluetoothTexts.NOTHING_CHOSEN)"),
            "MainActivity: the search explains a device being reconnected, and an empty choice gets the hint");
        boolean pairedListFound = false;
        for (File f : files) {
            String raw = read(f);
            String c = code(raw);
            String name = f.getName();
            boolean pairedList = name.equals("PairedBluetoothList.java");   // the Android 6-7 path (install-time permission)
            check(!c.contains("createBond("), name + ": no pairing call");
            check(!c.contains("startScan(") && !c.contains("startDiscovery(") && !c.contains("startLeScan(") && !c.contains("getBluetoothLeScanner("),
                name + ": no scanning by the player");
            check(!c.contains("BLUETOOTH_SCAN") && !c.contains("BLUETOOTH_CONNECT") && !c.contains("ACCESS_FINE_LOCATION")
                && !c.contains("ACCESS_COARSE_LOCATION") && !c.contains("ACCESS_BACKGROUND_LOCATION"), name + ": no Nearby devices or location permission named");
            for (String line : c.split("\n")) {
                if (line.contains("requestPermissions(") || line.contains("checkSelfPermission(")) {
                    String u = line.toUpperCase(java.util.Locale.ROOT);
                    check(!u.contains("BLUETOOTH") && !u.contains("LOCATION") && !u.contains("NEARBY"), name + ": no Bluetooth or location permission asked: " + line.trim());
                }
            }
            boolean bluetooth = raw.contains("android.bluetooth.");
            if (pairedList) {
                pairedListFound = true;
                check(c.contains("BluetoothMidiPlan.PAIRED_LIST_UP_TO_API"), name + ": the paired list is guarded to Android 7.1 and older");
                continue;
            }
            check(!c.contains("getBondedDevices("), name + ": no paired list outside the Android 6-7 path");
            if (bluetooth) {
                check(!c.contains(".getName()"), name + ": no device-name call in a Bluetooth file (it needs Nearby devices on Android 12+)");
                check(!c.contains(".isEnabled()") && !c.contains(".enable()") && !c.contains("getRemoteLeDevice("), name + ": no Bluetooth call that needs a permission");
            }
        }
        check(pairedListFound || !new File(android, "player/src/main/java/org/midibottleneck/player/BluetoothPick.java").exists(),
            "the Android 6-7 paired list lives in its own guarded file");
    }
}

package org.midibottleneck.player;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;

import org.midibottleneck.player.picker.Availability;
import org.midibottleneck.player.picker.Backend;
import org.midibottleneck.player.picker.Crumbs;
import org.midibottleneck.player.picker.DlsNames;
import org.midibottleneck.player.picker.Entries;
import org.midibottleneck.player.picker.Entry;
import org.midibottleneck.player.picker.FileBackend;
import org.midibottleneck.player.picker.NameFilter;
import org.midibottleneck.player.picker.PickerStore;
import org.midibottleneck.player.picker.Search;
import org.midibottleneck.player.picker.TextStore;
import org.midibottleneck.player.picker.Texts;
import org.midibottleneck.player.picker.Volume;

/**
 * The file picker's portable logic (stores, sorting, filtering by MidiTypes, search, breadcrumbs, gray states, the plain-file
 * backend on a real temporary folder with a listing benchmark) and the facts the Android parts must keep (manifest
 * permissions, the picker never writes, Open MIDI opens the picker, the system chooser stays reachable).
 * Arguments: AndroidManifest.xml, the picker folder (package picker), the player folder (picker screens), MainActivity.java.
 */
public final class PickerHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    static final NameFilter MIDI = new NameFilter() {
        @Override public boolean accept(String n) { return MidiTypes.hasMidiExtension(n); }
    };

    static Entry file(String name, long size, long modified) { return new Entry(name, "/x/" + name, false, size, modified); }
    static Entry dir(String name) { return new Entry(name, "/x/" + name, true, 0, 0); }

    static List<String> names(List<Entry> l) {
        List<String> out = new ArrayList<String>();
        for (Entry e : l) out.add(e.name);
        return out;
    }

    static final class MapStore implements TextStore {
        final Map<String, String> m = new HashMap<String, String>();
        @Override public String get(String k) { return m.get(k); }
        @Override public void put(String k, String v) { m.put(k, v); }
    }

    static final PickerStore.Place INTERNAL = new PickerStore.Place("Internal storage", "/storage/emulated/0", Volume.INTERNAL);
    static final PickerStore.Place USB = new PickerStore.Place("USB storage", "/storage/ABCD-1234", Volume.USB);

    static List<Volume> volumes() {
        return Arrays.asList(new Volume("Internal storage", "/storage/emulated/0", Volume.INTERNAL, 48_200_000_000L, 128_000_000_000L),
                new Volume("SD card", "/storage/1111-2222", Volume.SD, 112_000_000_000L, 128_000_000_000L));
    }

    static void sorting() {
        List<Entry> l = new ArrayList<Entry>(Arrays.asList(file("b.mid", 10, 5), file("a.mid", 30, 9), dir("Zed"), dir("alpha"), file("track10.mid", 1, 1), file("track2.mid", 1, 1)));
        Entries.sort(l, Entries.BY_NAME);
        check(names(l).equals(Arrays.asList("alpha", "Zed", "a.mid", "b.mid", "track2.mid", "track10.mid")), "name order: folders first, natural, case-insensitive: " + names(l));
        Entries.sort(l, Entries.BY_NEWEST);
        check(names(l).subList(0, 2).equals(Arrays.asList("alpha", "Zed")) && l.get(2).name.equals("a.mid") && l.get(3).name.equals("b.mid"), "newest first, folders still first");
        Entries.sort(l, Entries.BY_SIZE);
        check(l.get(2).name.equals("a.mid") && l.get(3).name.equals("b.mid"), "largest first");
        check(Entries.naturalCompare("a", "A") != 0 && Math.signum(Entries.naturalCompare("a", "B")) < 0, "natural compare ignores case but stays stable");
        check(Entries.naturalCompare("x007", "x7") != 0 && Entries.naturalCompare("x8", "x007") > 0, "digit runs with zeros");
    }

    static void filtering() {
        List<Entry> all = Arrays.asList(file("a.MID", 1, 1), file("b.mp3", 1, 1), file("c.kar", 1, 1), file("d.rmi", 1, 1), file("e.smf", 1, 1), file("f.midi", 1, 1), file("g.zip", 1, 1),
                file(".hidden.mid", 1, 1), dir("Music"), dir(".thumbnails"), file("notes.txt", 1, 1));
        List<String> n = names(Entries.shown(all, MIDI));
        check(n.equals(Arrays.asList("a.MID", "c.kar", "d.rmi", "e.smf", "f.midi", "g.zip", "Music")), "only folders and supported files: " + n);
    }

    static void texts() {
        check(Entries.sizeText(0).equals("0 B") && Entries.sizeText(84 * 1024).equals("84 KB") && Entries.sizeText(100).equals("100 B"), "size text small");
        check(Entries.sizeText((long) (61.2 * 1024 * 1024)).equals("61.2 MB") && Entries.sizeText(3L * 1024 * 1024 * 1024).equals("3.0 GB"), "size text MB, GB");
        check(Entries.itemsText(1).equals("1 item") && Entries.itemsText(48).equals("48 items") && Entries.itemsText(-1).isEmpty(), "items text");
        check(Entries.spaceText(volumes().get(0)).endsWith("free of 119.2 GB") || Entries.spaceText(volumes().get(0)).contains("free of"), "space text: " + Entries.spaceText(volumes().get(0)));
        TimeZone tz = TimeZone.getTimeZone("America/New_York");
        java.util.Calendar c = java.util.Calendar.getInstance(tz, Locale.US);
        c.clear(); c.set(2026, java.util.Calendar.OCTOBER, 30, 15, 0, 0);
        long now = c.getTimeInMillis();
        check(Texts.group(now, now - 3600_000, tz) == Texts.TODAY, "an hour ago is today");
        check(Texts.group(now, now - 18 * 3600_000L, tz) == Texts.YESTERDAY, "18 hours ago is yesterday");
        check(Texts.group(now, now - 3 * 86_400_000L, tz) == Texts.EARLIER, "three days ago is earlier");
        check(Texts.group(now, now + 5000, tz) == Texts.TODAY, "the future counts as today");
        check(Texts.when(now, now - 3 * 86_400_000L, tz, Locale.US).equals("Oct 27"), "older date: " + Texts.when(now, now - 3 * 86_400_000L, tz, Locale.US));
        check(Texts.when(now, now - 400 * 86_400_000L, tz, Locale.US).contains("2025"), "date of an earlier year has the year");
    }

    static void search() {
        check(Search.find("Bach - Toccata.mid", "bach") == 0 && Search.find("Prelude in C - J.S. Bach.mid", "  BACH ") == 20, "case-insensitive, trimmed");
        check(Search.find("a.mid", "") == -1 && Search.find("a.mid", "   ") == -1 && Search.find("a.mid", null) == -1 && Search.find("a.mid", "zz") == -1, "empty or absent text matches nothing");
        check(Search.find("\u00dcn\u00efcode.mid", "\u00fcn\u00ef") == 0, "non-ASCII letters");
    }

    /** the place found is marked in the row's name; a place past its end ended the app. */
    static void marking() {
        final String[][] c = { { "\u0130stanbul.mid", "mid" }, { "\u0130\u0130\u0130x", "x" }, { "a\u0130.mid", "\u0130" }, { "\u0130stanbul.mid", "istanbul" },
            { "\u039f\u0394\u039f\u03a3.mid", "\u03bf\u03b4\u03bf\u03c2" }, { "stra\u00dfe.mid", "\u00dfe" }, { "\u30c6\u30b9\u30c8.mid", "\u30b9\u30c8" } };
        final int[] want = { 9, 3, 1, 0, 0, 4, 1 };
        for (int i = 0; i < c.length; i++) {
            final int at = Search.find(c[i][0], c[i][1]);
            check(at == want[i] && at + Search.length(c[i][1]) <= c[i][0].length(), "name " + i + ": found at " + at + " (wanted " + want[i] + ") of " + c[i][0].length() + " letters");
        }
    }

    /** Stop pressed (or more typed) while a folder is being read: nothing of that folder is reported any more. */
    static void stoppedWhileReading() {
        final Search.Stop stop = new Search.Stop();
        final TreeBackend b = new TreeBackend() {
            @Override public List<Entry> list(String path, NameFilter f) throws IOException { List<Entry> l = super.list(path, f); stop.stop(); return l; }
        };
        b.tree.put("/r", Arrays.asList(fileAt("/r/bach 1.mid"), fileAt("/r/bach 2.mid")));
        final int[] n = new int[1];
        final Search.Result r = Search.walk(b, Arrays.asList("/r"), "bach", MIDI, 100, stop, new Search.Listener() {
            @Override public void found(Entry f, String root) { n[0]++; }
            @Override public void progress(int looked, int fnd, String folder, int skipped) { }
        });
        check(n[0] == 0 && r.stopped, "a search stopped while it read a folder reports no file of it: " + n[0]);
    }

    /** two searches at once: the older, still in its folder, keeps its files and its "stopped" to itself. */
    static void twoSearches() throws Exception {
        final java.util.concurrent.CountDownLatch inside = new java.util.concurrent.CountDownLatch(1), go = new java.util.concurrent.CountDownLatch(1);
        final TreeBackend slow = new TreeBackend() {
            @Override public List<Entry> list(String path, NameFilter f) throws IOException {
                inside.countDown();
                try { go.await(5, java.util.concurrent.TimeUnit.SECONDS); } catch (InterruptedException e) { throw new IOException(e); }
                return super.list(path, f);
            }
        };
        final TreeBackend quick = new TreeBackend();
        for (TreeBackend b : new TreeBackend[] { slow, quick }) b.tree.put("/r", Arrays.asList(fileAt("/r/ba.mid"), fileAt("/r/bach.mid")));
        final org.midibottleneck.player.picker.SearchRun old = new org.midibottleneck.player.picker.SearchRun("ba"), now = new org.midibottleneck.player.picker.SearchRun("bach");
        final Runnable nothing = new Runnable() { @Override public void run() { } };
        final Thread t = new Thread(new Runnable() { @Override public void run() { old.walk(slow, Arrays.asList("/r"), MIDI, 100, nothing); } });
        t.start();
        check(inside.await(5, java.util.concurrent.TimeUnit.SECONDS), "the older search is reading its folder");
        old.stop();
        now.walk(quick, Arrays.asList("/r"), MIDI, 100, nothing);
        go.countDown();
        t.join(5000);
        final org.midibottleneck.player.picker.SearchRun.News n = now.take(), o = old.take();
        check(n.files.size() == 1 && n.files.get(0).name.equals("bach.mid") && n.done && !n.stopped && n.looked == 2 && n.found == 1, "the new search has its own files and figures");
        check(o.done && o.stopped && o.files.isEmpty(), "the older one ends as stopped, with nothing");
        check(now.take().files.isEmpty() && now.take().done, "files are handed over once, the figures stay");
    }

    /** leaving a folder that is still being read, and opening another one before its answer. */
    static void folderAnswers() {
        final org.midibottleneck.player.picker.FolderState f = new org.midibottleneck.player.picker.FolderState();
        final List<Entry> a = Arrays.asList(fileAt("/a/1.mid")), b = Arrays.asList(fileAt("/b/2.mid"));
        final int first = f.begin("/a");
        check(f.loading && !f.mustRead(), "a folder asked for is loading");
        f.leave();
        check(!f.loading && f.path == null && !f.answered(first, a, null) && f.entries == null, "left while it was read: not loading, and the late answer is dropped");
        f.path = "/b";
        check(f.mustRead(), "a folder set after that is read");
        final int second = f.begin("/a"), third = f.begin("/b");
        check(!f.answered(second, a, null) && f.loading && f.answered(third, b, null) && f.entries == b && !f.loading, "only the newest folder's answer is shown");
        final int fourth = f.begin("/c");
        check(f.answered(fourth, null, "gone") && f.mustRead(), "a folder that could not be read is tried again when shown again");
    }

    /** A made-up tree for the walk: counts calls, can pretend two paths are one folder (a link back up). */
    static class TreeBackend implements Backend {
        final Map<String, List<Entry>> tree = new HashMap<String, List<Entry>>();
        int listed;
        @Override public List<Volume> volumes() { return PickerHostTest.volumes(); }
        @Override public List<Entry> list(String path, NameFilter f) throws IOException {
            listed++;
            List<Entry> l = tree.get(path);
            if (l == null) throw new IOException("denied");
            return Entries.shown(l, f);
        }
        @Override public boolean exists(String path) { return tree.containsKey(path); }
        @Override public String identity(String path) { return path.endsWith("/loop") ? "/r" : path; }
    }

    static void walk() {
        TreeBackend b = new TreeBackend();
        b.tree.put("/r", Arrays.asList(dirAt("/r/A"), dirAt("/r/loop"), dirAt("/r/locked"), fileAt("/r/Bach one.mid"), fileAt("/r/readme.txt"), dirAt("/r/.hidden")));
        b.tree.put("/r/A", Arrays.asList(dirAt("/r/A/B"), fileAt("/r/A/prelude BACH.kar")));
        b.tree.put("/r/A/B", Arrays.asList(fileAt("/r/A/B/deep.bach.mid"), fileAt("/r/A/B/other.mid")));
        b.tree.put("/r/loop", Arrays.asList(fileAt("/r/loop/should-not-be-read.mid")));
        final List<String> found = new ArrayList<String>();
        final int[] last = new int[3];
        Search.Listener l = new Search.Listener() {
            @Override public void found(Entry f, String root) { found.add(f.path); }
            @Override public void progress(int looked, int fnd, String folder, int skipped) { last[0] = looked; last[1] = fnd; last[2] = skipped; }
        };
        Search.Result r = Search.walk(b, Arrays.asList("/r"), "bach", MIDI, 100, new Search.Stop(), l);
        check(found.size() == 3 && found.contains("/r/Bach one.mid") && found.contains("/r/A/prelude BACH.kar") && found.contains("/r/A/B/deep.bach.mid"), "walk finds names in the folder and below: " + found);
        check(r.found == 3 && r.looked == 4 && r.skipped == 1 && !r.stopped && !r.capped, "walk counts: looked " + r.looked + " found " + r.found + " skipped " + r.skipped);
        check(last[0] == 4 && last[1] == 3 && last[2] == 1, "the last progress call has the final counts");
        check(!found.contains("/r/loop/should-not-be-read.mid") && b.listed == 4, "a folder that is a link back up is read once: lists " + b.listed);
        found.clear();
        r = Search.walk(b, Arrays.asList("/r"), "mid", MIDI, 2, new Search.Stop(), l);
        check(r.capped && found.size() == 2, "walk stops at the result limit");
        Search.Stop stop = new Search.Stop();
        stop.stop();
        r = Search.walk(b, Arrays.asList("/r"), "bach", MIDI, 100, stop, l);
        check(r.stopped && r.looked == 0, "Stop ends the walk at once");
        check(Crumbs.relativeFolders("/r", "/r/A/B/x.mid", "R").equals("A \u203A B") && Crumbs.relativeFolders("/r", "/r/x.mid", "R").equals("R"), "result row folder text");
    }

    static Entry dirAt(String p) { return new Entry(p.substring(p.lastIndexOf('/') + 1), p, true, 0, 0); }
    static Entry fileAt(String p) { return new Entry(p.substring(p.lastIndexOf('/') + 1), p, false, 1, 1); }

    static void crumbs() {
        List<Volume> v = volumes();
        String line = Crumbs.line(v, "/storage/emulated/0/Music/MIDI");
        check(line.equals("Internal storage \u203A Music \u203A MIDI"), "crumb line: " + line);
        List<Crumbs.Crumb> c = Crumbs.of(v, "/storage/1111-2222/Black/Deep");
        check(c.size() == 3 && c.get(0).label.equals("SD card") && c.get(0).path.equals("/storage/1111-2222") && c.get(2).path.equals("/storage/1111-2222/Black/Deep"), "crumb paths");
        check(Crumbs.parent(v, "/storage/emulated/0/Music/MIDI").equals("/storage/emulated/0/Music"), "parent");
        check(Crumbs.parent(v, "/storage/emulated/0") == null && Crumbs.parent(v, "/storage/emulated/0/") == null, "a volume root has no parent: Up leaves to the list of places");
        check(Crumbs.volumeOf(v, "/storage/emulated/01/x") == null, "a name that only starts like a root is not inside it");
        check(Crumbs.of(v, "/mnt/other/a/b").size() == 4, "unknown place: plain segments");
        check(Crumbs.of(v, "").isEmpty(), "empty path");
    }

    static void stores() {
        MapStore ms = new MapStore();
        PickerStore s = new PickerStore(ms);
        check(s.remember() && s.recent().isEmpty() && s.faves().isEmpty() && s.lastFolder().isEmpty(), "fresh store: remembers by default, all empty");
        for (int i = 0; i < 60; i++) s.addRecent(new PickerStore.Recent("/storage/emulated/0/M/f" + i + ".mid", "f" + i + ".mid", i, 1000 + i, INTERNAL));
        List<PickerStore.Recent> r = s.recent();
        check(r.size() == PickerStore.RECENT_MAX && r.get(0).name.equals("f59.mid") && r.get(49).name.equals("f10.mid"), "recent list is capped at 50, newest first");
        s.addRecent(new PickerStore.Recent("/storage/emulated/0/M/f30.mid", "f30.mid", 30, 5000, INTERNAL));
        r = s.recent();
        check(r.size() == 50 && r.get(0).name.equals("f30.mid") && r.get(0).opened == 5000 && r.get(1).name.equals("f59.mid"), "reopening moves a file to the top without a duplicate");
        s.removeRecent("/storage/emulated/0/M/f30.mid");
        check(s.recent().size() == 49 && s.recent().get(0).name.equals("f59.mid"), "remove one");
        s.addRecent(new PickerStore.Recent("/a/odd\tname\nx\\y.mid", "odd\tname\nx\\y.mid", 7, 9, USB));
        PickerStore.Recent odd = s.recent().get(0);
        check(odd.path.equals("/a/odd\tname\nx\\y.mid") && odd.name.equals("odd\tname\nx\\y.mid") && odd.place.kind == Volume.USB && odd.place.root.equals("/storage/ABCD-1234"), "tabs, newlines and backslashes survive");
        ms.put(PickerStore.KEY_RECENT, "garbage line\n/a/b.mid\tb.mid\t5\t7\tInternal storage\t/storage/emulated/0\t0\n\t\t\n/c.mid\tc\tx\t-1\tL\tR\t0");
        check(s.recent().size() == 1 && s.recent().get(0).path.equals("/a/b.mid"), "damaged lines are skipped, the good one stays: " + s.recent().size());
        s.clearRecent();
        check(s.recent().isEmpty(), "clear the recent list");
        s.addRecent(new PickerStore.Recent("/a.mid", "a.mid", 1, 1, INTERNAL));
        s.setRemember(false);
        check(!s.remember() && s.recent().isEmpty(), "switching Remember off empties the list");
        s.addRecent(new PickerStore.Recent("/b.mid", "b.mid", 1, 1, INTERNAL));
        check(s.recent().isEmpty(), "nothing is added while Remember is off");
        s.setRemember(true);
        s.addRecent(new PickerStore.Recent("/b.mid", "b.mid", 1, 1, INTERNAL));
        check(s.remember() && s.recent().size() == 1, "on again");
        ms.put(PickerStore.KEY_REMEMBER, "banana");
        check(s.remember(), "a damaged switch value means the default (on)");

        s.setLastFolder("/storage/emulated/0/Music");
        check(s.lastFolder().equals("/storage/emulated/0/Music"), "last folder");

        PickerStore.Fave a = new PickerStore.Fave("/storage/emulated/0/Music", "Music", INTERNAL), b = new PickerStore.Fave("/storage/ABCD-1234/Old demos", "Old demos", USB);
        check(s.toggleFave(a) && s.toggleFave(b) && s.isFave(a.path) && s.faves().size() == 2, "add two Faves");
        check(!s.toggleFave(a) && !s.isFave(a.path) && s.faves().size() == 1, "toggling again removes");
        s.toggleFave(a);
        check(names(s.faves()).equals(Arrays.asList("Old demos", "Music")), "order is the order added");
        check(s.moveFave(a.path, -1) && s.faves().get(0).path.equals(a.path) && !s.moveFave(a.path, -1) && !s.moveFave(b.path, 1), "move up, stops at the ends");
        check(s.moveFave(b.path, -1) && s.faves().get(0).path.equals(b.path), "move up again swaps back");
        s.moveFave(a.path, -1);
        check(s.faves().get(1).place.kind == Volume.USB && s.faves().get(1).place.label.equals("USB storage"), "a Fave keeps where it lives");
        s.removeFave(b.path);
        check(s.faves().size() == 1, "remove a Fave");
        ms.put(PickerStore.KEY_FAVES, "x\ny\tz\t\t\t0\t\t\t\t");
        check(s.faves().isEmpty(), "damaged Faves lines are skipped");
        // a store that throws never stops the picker
        PickerStore bad = new PickerStore(new TextStore() {
            @Override public String get(String k) { throw new IllegalStateException(); }
            @Override public void put(String k, String v) { throw new IllegalStateException(); }
        });
        bad.addRecent(new PickerStore.Recent("/a.mid", "a.mid", 1, 1, INTERNAL));
        bad.toggleFave(a);
        check(bad.recent().isEmpty() && bad.faves().isEmpty() && bad.remember(), "a failing store gives empty lists and never throws");
    }

    static List<String> names(java.util.Collection<PickerStore.Fave> l) {
        List<String> out = new ArrayList<String>();
        for (PickerStore.Fave f : l) out.add(f.name);
        return out;
    }

    static void gray() {
        TreeBackend b = new TreeBackend();
        b.tree.put("/storage/emulated/0/Music", new ArrayList<Entry>());
        b.tree.put("/storage/emulated/0/Music/a.mid", new ArrayList<Entry>());
        List<Volume> v = volumes();
        check(Availability.of(b, v, INTERNAL, "/storage/emulated/0/Music/a.mid") == Availability.OK, "present file is not gray");
        check(Availability.of(b, v, INTERNAL, "/storage/emulated/0/Music/moved.mid") == Availability.NOT_FOUND, "moved file: not found");
        check(Availability.of(b, v, USB, "/storage/ABCD-1234/x.mid") == Availability.DISK_NOT_CONNECTED, "disk gone: not connected");
        check(Availability.note(Availability.DISK_NOT_CONNECTED).equals("not connected") && Availability.note(Availability.OK).isEmpty(), "gray notes");
        check(Availability.message(Availability.DISK_NOT_CONNECTED, true).contains("disk that is not connected") && Availability.message(Availability.NOT_FOUND, false).startsWith("This file"), "gray messages are plain sentences");
    }

    static void backend() throws Exception {
        Path root = Files.createTempDirectory("pickertest");
        try {
            Files.createDirectories(root.resolve("Classical/Organ"));
            Files.createDirectories(root.resolve(".thumbnails"));
            Files.write(root.resolve("a.mid"), new byte[2000]);
            Files.write(root.resolve("b.txt"), new byte[10]);
            Files.write(root.resolve(".c.mid"), new byte[10]);
            Files.write(root.resolve("Classical/Organ/Bach Toccata.MID"), new byte[500]);
            Files.write(root.resolve("Classical/other.kar"), new byte[5]);
            final String rp = root.toString().replace('\\', '/');
            FileBackend fb = new FileBackend(new FileBackend.VolumeSource() {
                @Override public List<Volume> volumes() { return Arrays.asList(new Volume("Temp", rp, Volume.INTERNAL, -1, -1)); }
            });
            List<Entry> top = fb.list(rp, MIDI);
            Entries.sort(top, Entries.BY_NAME);
            check(names(top).equals(Arrays.asList("Classical", "a.mid")), "backend lists folders and midi files only, no dot names: " + names(top));
            check(top.get(1).size == 2000 && top.get(1).modified > 0 && top.get(0).dir && top.get(1).path.equals(rp + "/a.mid"), "backend gives size, time and path");
            boolean threw = false;
            try { fb.list(rp + "/nope", MIDI); } catch (IOException e) { threw = true; }
            check(threw, "an unreadable or missing folder throws IOException");
            check(fb.exists(rp + "/a.mid") && !fb.exists(rp + "/zzz.mid") && !fb.exists(null), "exists");
            final List<String> found = new ArrayList<String>();
            Search.Result r = Search.walk(fb, Arrays.asList(rp), "bach", MIDI, 10, new Search.Stop(), new Search.Listener() {
                @Override public void found(Entry f, String rootPath) { found.add(f.name); }
                @Override public void progress(int a, int b, String c, int d) { }
            });
            check(found.equals(Arrays.asList("Bach Toccata.MID")) && r.looked == 3, "walk on real folders (case-insensitive, midi files only looked at): " + found + " looked " + r.looked);
        } finally {
            deleteTree(root.toFile());
        }
    }

    /** Listing a folder of 10,000 files and walking 2,000 folders: the plain way, timed (a PC's disk, not the phone's). */
    static void benchmark() throws Exception {
        Path root = Files.createTempDirectory("pickerbench");
        try {
            Path big = root.resolve("big");
            Files.createDirectories(big);
            for (int i = 0; i < 10_000; i++) Files.write(big.resolve("song" + i + (i % 7 == 0 ? ".txt" : ".mid")), new byte[16]);
            for (int d = 0; d < 2_000; d++) {
                Path dd = root.resolve("d" + (d % 40)).resolve("s" + d);
                Files.createDirectories(dd);
                Files.write(dd.resolve("f" + d + ".mid"), new byte[16]);
            }
            final String rp = root.toString().replace('\\', '/');
            FileBackend fb = new FileBackend(new FileBackend.VolumeSource() {
                @Override public List<Volume> volumes() { return new ArrayList<Volume>(); }
            });
            long t0 = System.nanoTime();
            List<Entry> l = fb.list(rp + "/big", MIDI);
            Entries.sort(l, Entries.BY_NAME);
            long t1 = System.nanoTime();
            check(l.size() == 10_000 - 1429, "10,000-entry folder lists " + l.size());
            Search.Result r = Search.walk(fb, Arrays.asList(rp), "f19", MIDI, 5000, new Search.Stop(), new Search.Listener() {
                @Override public void found(Entry f, String root) { }
                @Override public void progress(int a, int b, String c, int d) { }
            });
            long t2 = System.nanoTime();
            check(r.folders >= 2000 && r.found > 0, "walk over " + r.folders + " folders found " + r.found);
            System.out.println("benchmark (PC, plain java.io): list and sort 10,000 entries " + (t1 - t0) / 1_000_000 + " ms; walk " + r.folders + " folders, "
                    + r.looked + " files " + (t2 - t1) / 1_000_000 + " ms");
        } finally {
            deleteTree(root.toFile());
        }
    }

    static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        f.delete();
    }

    static String read(String path) throws Exception {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    static void sources(String[] args) throws Exception {
        String manifest = read(args[0]);
        check(manifest.contains("android.permission.MANAGE_EXTERNAL_STORAGE"), "manifest: All files permission");
        check(manifest.contains("android.permission.READ_EXTERNAL_STORAGE"), "manifest: read permission for Android 10 and older");
        check(manifest.contains("requestLegacyExternalStorage=\"true\""), "manifest: legacy storage flag (Android 10 honours it)");
        check(!manifest.contains("android.permission.INTERNET"), "manifest: still no internet permission");
        check(!manifest.contains("WRITE_EXTERNAL_STORAGE"), "manifest: no write permission");
        check(manifest.contains(".PickerActivity"), "manifest: picker screen");

        List<String> picker = new ArrayList<String>();
        for (File f : new File(args[1]).listFiles()) if (f.getName().endsWith(".java")) picker.add(f.getPath());
        for (File f : new File(args[2]).listFiles()) if (f.getName().startsWith("Picker") && f.getName().endsWith(".java")) picker.add(f.getPath());
        check(picker.size() >= 12, "picker sources found: " + picker.size());
        for (String p : picker) {
            String src = read(p);
            String[] forbidden = { ".delete()", ".renameTo(", "FileOutputStream", "FileWriter", "mkdir", "createNewFile", "RandomAccessFile", "Files.write", "Files.delete", "Files.move", "ACTION_DELETE", "INTERNET" };
            for (String f : forbidden) {
                if (p.endsWith("PickerHostTest.java")) continue;
                check(!src.contains(f), new File(p).getName() + " never uses " + f + " (the picker only reads)");
            }
        }
        String main = read(args[3]);
        check(main.contains("PickerActivity.class") && main.contains("REQUEST_PICKER"), "Open MIDI opens the picker");
        check(main.contains("FilePicker.midi()"), "the system chooser stays reachable (Open any other way)");
        String screen = read(args[2] + "/PickerActivity.java");
        check(screen.contains("Open any other way"), "the picker offers 'Open any other way...'");
        check(screen.contains("Remember recent files") && screen.contains("Clear recent list"), "menu: Remember recent files, Clear recent list");
        check(screen.contains("Stop") && screen.contains("looked at"), "search shows progress and a Stop button");
        check(screen.contains("setContentDescription"), "accessibility names are set");
        String access = read(args[2] + "/PickerAccess.java");
        check(access.contains("isExternalStorageManager") && access.contains("ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION"), "All files permission is asked through Android's settings page");
        check(access.contains("READ_EXTERNAL_STORAGE") && access.contains("requestPermissions"), "Android 10 and older: the normal read permission");
    }

    static void dlsVariant() {
        check(DlsNames.isDls("Bank.dls") && DlsNames.isDls("BANK.DLS") && DlsNames.isDls("a.b.Dls") && !DlsNames.isDls("song.mid") && !DlsNames.isDls("dls") && !DlsNames.isDls("x.dlsx") && !DlsNames.isDls(null), ".dls filter, any letter case");
        List<Entry> all = Arrays.asList(file("a.dls", 1, 1), file("b.DLS", 1, 2), file("c.mid", 1, 3), file(".hidden.dls", 1, 4), dir("Banks"));
        List<Entry> shown = Entries.shown(all, DlsNames.FILTER);
        check(shown.size() == 3 && shown.get(2).dir, "DLS picker shows folders and .dls files only: " + shown.size());
        MapStore ms = new MapStore();
        PickerStore midi = new PickerStore(ms), dls = new PickerStore(ms, DlsNames.KEY_PREFIX);
        midi.setLastFolder("/storage/emulated/0/Music");
        check(dls.lastFolder().isEmpty(), "DLS picker has its own (empty) last folder");
        dls.setLastFolder("/storage/emulated/0/Banks");
        dls.addRecent(new PickerStore.Recent("/storage/emulated/0/Banks/a.dls", "a.dls", 5, 10, INTERNAL));
        check(midi.lastFolder().equals("/storage/emulated/0/Music") && midi.recent().isEmpty() && dls.recent().size() == 1
                && dls.lastFolder().equals("/storage/emulated/0/Banks"), "last folder and recent lists are kept apart");
        dls.setRemember(false);
        check(midi.remember() && !dls.remember(), "the Remember switch is separate too");
    }

    /** read from the source text, because the screen needs Android's classes. */
    static void folderStates(String src) {
        final String s = src.replaceAll("\\s+", " ");
        final int from = s.indexOf("private void setTab("), to = s.indexOf("private void setSort(");
        check(from > 0 && to > from, "the tab change is found in the source");
        check(s.indexOf("folderState().mustRead()) {", from) > 0 && s.indexOf("loadFolder(folderState(), folderState().path);", from) < to
            && s.indexOf("loadFolder(folderState(), folderState().path);", from) > 0, "Latest and Browse: a folder that is known but not read (the screen was rebuilt) is read before it is shown");
        check(!s.replace("browse.path = saved.getString(", "").contains("browse.path = ") && !s.contains("fs.path = "), "a folder is opened and left only through FolderState");
        check(s.contains("if (!searching) setTab(tab); else if (searchRootPath == null) startSearch("), "a late list of storage places does not close an open search");
        check(s.contains("if (result != null && fs.sort != sortedBy) Entries.sort(result, fs.sort);"), "an order chosen while a folder is read is the one shown");
    }

    public static void main(String[] args) throws Exception {
        dlsVariant();
        sorting();
        filtering();
        texts();
        search();
        marking();
        stoppedWhileReading();
        twoSearches();
        folderAnswers();
        walk();
        crumbs();
        stores();
        gray();
        backend();
        benchmark();
        sources(args);
        folderStates(read(args[2] + "/PickerActivity.java"));
        System.out.println("PickerHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}

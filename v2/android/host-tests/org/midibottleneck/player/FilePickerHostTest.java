package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.List;

/**
 * the two open buttons. The Android classes are not available on the PC, so the intent is checked in two
 * parts: the data it is built from ({@link MidiTypes}, plain Java) and the source of {@code FilePicker.midi()} /
 * {@code any()} / the main screen (the intent action, category, type, extra and chooser must be there; the old third button
 * must be gone). Arguments: FilePicker.java, MainActivity.java, help_text.cpp.
 */
public final class FilePickerHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    static String read(String path) throws Exception {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    /** The text of one method: from its signature to the first line that is exactly "    }". */
    static String method(String source, String signature) {
        int at = source.indexOf(signature);
        if (at < 0) return "";
        int end = source.indexOf("\n    }", at);
        return end < 0 ? source.substring(at) : source.substring(at, end);
    }

    public static void main(String[] args) throws Exception {
        List<String> types = Arrays.asList(MidiTypes.TYPES);
        for (String t : new String[] { "audio/midi", "audio/x-midi", "audio/mid", "audio/x-mid", "audio/sp-midi" })
            check(types.contains(t), "the MIDI type list has " + t);
        check(MidiTypes.PRIMARY_TYPE.equals("audio/midi") && types.contains(MidiTypes.PRIMARY_TYPE), "the request names audio/midi, which is in the list");
        check(Arrays.asList(MidiTypes.EXTENSIONS).contains(".rmi") && Arrays.asList(MidiTypes.EXTENSIONS).contains(".zip") && MidiTypes.hasMidiExtension("Song.ZIP") && MidiTypes.hasMidiExtension("Song.RMI"), ".rmi (RMID) is accepted");
        check(MidiTypes.hasMidiExtension("a.mid") && MidiTypes.hasMidiExtension("a.midi") && !MidiTypes.hasMidiExtension("a.mp3") && !MidiTypes.hasMidiExtension(null),
            "extension check");
        check(types.contains("audio/rmi") || types.contains("audio/x-rmi"), "an RMID type is in the list");

        String picker = read(args[0]);
        String midi = method(picker, "static Intent midi()");
        check(midi.contains("Intent.ACTION_GET_CONTENT"), "Open MIDI uses ACTION_GET_CONTENT (every file app can answer)");
        check(midi.contains("Intent.CATEGORY_OPENABLE"), "Open MIDI asks for openable files");
        check(midi.contains("setType(MidiTypes.PRIMARY_TYPE)"), "Open MIDI sets the type audio/midi");
        check(midi.contains("putExtra(Intent.EXTRA_MIME_TYPES, MidiTypes.TYPES)"), "Open MIDI sends the list of MIDI types");
        check(midi.contains("Intent.createChooser(i, MidiTypes.CHOOSER_TITLE)"), "Open MIDI shows Android's app chooser");
        String any = method(picker, "static Intent any()");
        check(any.contains("Intent.ACTION_OPEN_DOCUMENT") && any.contains("setType(\"*/*\")") && !any.contains("EXTRA_MIME_TYPES"),
            "Open any file is the unchanged system picker for everything");
        check(!picker.contains("otherApp"), "the third picker is gone");

        String main = read(args[1]);
        check(!main.contains("Other app") && !main.contains("openAppButton") && !main.contains("otherApp"), "the main screen has no \"Other app...\" button");
        check(main.contains("pick(FilePicker.midi())") && !main.contains("pick(FilePicker.any())"), "the main screen has the one picker, Open MIDI (P14-MAIN1 removed Open any file)");
        check(main.contains("openButton.setText(\"Open MIDI...\")") && !main.contains("Open any file"), "the one button label");
        // both Open MIDI controls use the raised, outlined button look with a folder
        check(main.contains("OpenMidiLook.apply(openButton, pal)") && read(Paths.get(args[1]).resolveSibling("PagesSheet.java").toString()).contains("OpenMidiLook.apply(openRow, pal)"),
                "the Setup tab button and the Pages sheet row both look like a button (OpenMidiLook)");
        // songs from other apps come in through a page without a screen, which hands them to the one main page
        String door = read(Paths.get(args[1]).resolveSibling("OpenSongActivity.java").toString());
        check(door.contains("Intent.ACTION_VIEW") && door.contains("Intent.ACTION_SEND") && door.contains("MainActivity.class") && main.contains("OpenSongActivity.song(intent)"),
                "files opened or shared from other apps are still handled");
        String manifest = read(Paths.get(args[1]).toAbsolutePath().normalize().getParent().resolve("../../../../AndroidManifest.xml").normalize().toString());
        int doorAt = manifest.indexOf("android:name=\".OpenSongActivity\""), doorEnd = doorAt < 0 ? -1 : manifest.indexOf("</activity>", doorAt);
        String entry = doorEnd < 0 ? "" : manifest.substring(doorAt, doorEnd);
        check(entry.contains("android.intent.action.VIEW") && entry.contains("android.intent.action.SEND") && manifest.indexOf("android.intent.action.VIEW") > doorAt,
                "Android offers the player for opening and sharing songs, through that page only");

        check(read(args[1]).contains("if (savedInstanceState == null && (getIntent().getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0) openFromIntent(getIntent());"),
                "a start from the recent apps does not open the song of the earlier start again");
        String handed = read(args[1]).replace("\r", "");
        int passed = handed.indexOf("        openChosen(uri);\n        startPlain();\n"), plain = handed.indexOf("private void startPlain()");
        String own = plain < 0 ? "" : handed.substring(plain, handed.indexOf("\n    }", plain));
        check(passed > 0 && own.contains("Intent.ACTION_MAIN") && own.contains("CATEGORY_LAUNCHER") && own.contains("FLAG_ACTIVITY_NEW_TASK") && own.contains("| Intent.FLAG_ACTIVITY_CLEAR_TOP") && own.contains("FLAG_ACTIVITY_SINGLE_TOP") && !own.contains("SONG") && !own.contains("GRANT"),
                "after a song from another app the recent apps list keeps a start without the song, so that it can open the closed player");
        int first = door.indexOf("startActivity(on);"), song = door.indexOf("on.putExtra(SONG, song);");
        check(first > 0 && song > first && door.indexOf("startActivity(on);", song) > song, "a start without the song comes before the one with it");

        String help = read(args[2]);
        int at = help.indexOf("kHelpOpenAndOutputAndroid[]");
        String androidOpen = at < 0 ? "" : help.substring(at, Math.min(help.length(), at + 1500));
        check(androidOpen.contains("**Open MIDI...**") && !androidOpen.contains("Open any file"), "Android Help names the Open MIDI button and no longer the removed Open any file button");
        check(!androidOpen.contains("Other app"), "Android Help no longer mentions \"Other app...\"");

        System.out.println("FilePickerHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}

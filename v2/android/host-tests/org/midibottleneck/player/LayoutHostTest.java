package org.midibottleneck.player;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashSet;
import java.util.Set;

/**
 * the design-F layout of the Android pages, checked without Android classes. Plain-Java parts: the tab model
 * ({@link TabModel}) and the Pages sheet's list ({@link PagesModel}): nothing the old top-right menu had may be missing.
 * Source checks (the Android classes cannot run on the PC): the main screen builds the three tabs and the sheet, keeps its
 * folding ids and controls; the Synth settings page has the six captions; the selected tab is never written to the
 * preferences. Arguments: MainActivity.java, SynthSettingsActivity.java, Remembered.java, Prefs.java, PagesSheet.java.
 */
public final class LayoutHostTest {
    static int checks, failures;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) { failures++; System.out.println("FAIL: " + what); }
    }

    static String read(String path) throws Exception {
        return new String(Files.readAllBytes(Paths.get(path)), StandardCharsets.UTF_8);
    }

    public static void main(String[] args) throws Exception {
        // ---- tabs
        check(TabModel.LABELS.length == 3, "three tabs");
        check(java.util.Arrays.equals(TabModel.LABELS, new String[] { "Setup", "Live", "Synth" }), "tab names and order (the third one is named from the output at run time)");
        TabModel.reset();
        check(TabModel.selected() == TabModel.SETUP, "a new run starts on Setup");
        check(TabModel.select(TabModel.LIVE) && TabModel.selected() == TabModel.LIVE, "selecting Live works");
        check(!TabModel.select(TabModel.LIVE), "selecting the same tab changes nothing");
        check(!TabModel.select(-1) && !TabModel.select(3) && TabModel.selected() == TabModel.LIVE, "an index outside the tabs is ignored");
        TabModel.reset();

        // ---- the Pages sheet: six pages, seven options
        String[] wantPages = { "Analysis", "Channels", "Track routing", "Help", "About" };   // P16: no "Synth settings" entry (the synth tab is one tap away)
        check(PagesModel.PAGES.length == wantPages.length, "five pages");
        Set<Integer> ids = new HashSet<Integer>();
        for (int i = 0; i < wantPages.length; i++) {
            check(PagesModel.PAGES[i].label.equals(wantPages[i]), "page " + i + " is " + wantPages[i]);
            check(PagesModel.PAGES[i].id == i && ids.add(PagesModel.PAGES[i].id), "page ids are 0..4 and unique");
            check(PagesModel.PAGES[i].description != null && !PagesModel.PAGES[i].description.isEmpty(), "page " + i + " has a spoken description");
        }
        PagesModel.Page analysis = PagesModel.PAGES[PagesModel.ANALYSIS], channels = PagesModel.PAGES[PagesModel.CHANNELS],
                routing = PagesModel.PAGES[PagesModel.ROUTING];
        check(!PagesModel.available(analysis, false, true, true) && PagesModel.available(analysis, true, false, false), "Analysis needs seeking to be possible");
        check(!PagesModel.available(channels, true, false, true) && PagesModel.available(channels, false, true, false), "Channels needs a loaded file");
        check(!PagesModel.available(routing, true, true, false) && PagesModel.available(routing, false, false, true), "Track routing needs a file and a stopped player");
        check(PagesModel.available(PagesModel.PAGES[PagesModel.HELP], false, false, false)
                && PagesModel.available(PagesModel.PAGES[PagesModel.ABOUT], false, false, false), "Help and About are always available");
        check("Load a file first.".equals(analysis.whyNot) && "Load a file first.".equals(channels.whyNot)
                && "Load a file and stop playback first.".equals(routing.whyNot), "the reasons are the old menu's");
        String[] wantOptions = { "Apply queue limit without slowdown", org.midibottleneck.words.UiWords.QUEUE_AGE_LIMIT_OPTION, "Chase MIDI state on Play/Seek",
                "Preserve playback queue on Pause and Seek", "Output-paced timeline", "Scale note interval by note traffic",
                "USB sending: Honest" };
        // the row for a file that holds several songs
        check("Songs in this file (2)".equals(PagesModel.songsText("Songs in this file", 2)) && "Songs in this zip (1,200)".equals(PagesModel.songsText("Songs in this zip", 1200)),
                "the songs row names the list and counts the songs");
        check(PagesModel.songsDescription("Songs in this zip", 3).startsWith("Songs in this zip (3). Opens the list"), "a screen reader hears what the songs row opens");
        String[] songs = { "Slow one", "Fast one", "Fast one (song 3)" };
        for (int i = 0; i < songs.length; i++) check(PagesModel.isListedSong(songs, i, songs[i]), "a tap on song " + (i + 1) + " loads that song");
        check(!PagesModel.isListedSong(songs, 0, "Fast one") && !PagesModel.isListedSong(songs, 1, "Slow one"), "another file's song in the same place is refused");
        check(!PagesModel.isListedSong(songs, 3, "Slow one") && !PagesModel.isListedSong(songs, -1, "Slow one") && !PagesModel.isListedSong(new String[0], 0, "Slow one"),
                "a place outside the present list is refused");
        String list = read(new java.io.File(new java.io.File(args[0]).getParentFile(), "SongListDialog.java").getPath());
        String host = read(new java.io.File(new java.io.File(args[0]).getParentFile(), "PlayerHost.java").getPath()), activity = read(args[0]);
        check(activity.contains("names = br == null ? new String[0] : br.listedSongs()") && activity.contains("br.listedSongsTitle(), names, br.listedSongIndex()")
                && list.contains(".setSingleChoiceItems(names, loaded,"), "the list shows the core's songs and marks the loaded one");
        check(list.contains("listener.onChosen(which, names[which]);") && activity.contains("host.openListedSong(index, name)")
                && host.contains("PagesModel.isListedSong(bridge.listedSongs(), index, name)") && host.contains("bridge.openListedSong(index);"), "the tapped line's place and name reach the core");
        check(PagesModel.OPTION_COUNT == 7, "six switches and the USB sending row");
        for (int i = 0; i < wantOptions.length; i++) check(PagesModel.optionText(i, "Honest").equals(wantOptions[i]), "option " + i + " text");
        // the allowance row sits directly under "Output-paced timeline" and opens its dialog
        check(PagesModel.PACED_TOGGLE == 4 && PagesModel.optionText(PagesModel.PACED_TOGGLE, "Honest").equals("Output-paced timeline"), "the allowance row follows the Output-paced timeline switch");
        check(PagesModel.allowanceText(0).equals("Output-paced timeline allowance: None") && PagesModel.allowanceText(20000).equals("Output-paced timeline allowance: 20 ms"), "the row says None or milliseconds");

        // ---- sources
        String main = read(args[0]), synthPage = read(args[1]), remembered = read(args[2]), prefs = read(args[3]), sheet = read(args[4]);
        check(remembered.contains("TOGGLES = PagesModel.TOGGLES") && remembered.contains("userChoseUsbSend(UsbSendMode mode)"),
                "Remembered counts the same six toggles as the sheet and remembers the USB sending choice");
        check(sheet.contains("PagesModel.TOGGLES") && sheet.contains("PagesModel.usbText") && sheet.contains("PagesModel.PAGES") && sheet.contains("CheckBox"),
                "the sheet is built from the model: every page, every option, as switches");
        check(PagesModel.OPEN_MIDI.equals("Open MIDI...") && PagesModel.OPEN_MIDI_DESCRIPTION.startsWith("Open MIDI"), "the sheet's first row is Open MIDI...");
        check(sheet.contains("PagesModel.OPEN_MIDI") && sheet.contains("cb.openMidiClicked()") && sheet.indexOf("openRow = Ui.text") < sheet.indexOf("Look.caption(a, pal, org.midibottleneck.words.UiWords.PAGES_AND_OPTIONS)"),
                "Open MIDI... is the first row of the sheet and calls the main screen's open method");
        check(main.contains("void openMidiOrCancel()") && main.contains("@Override public void onClick(View v) { openMidiOrCancel(); }")
                && main.contains("@Override public void openMidiClicked() { openMidiOrCancel(); }") && main.indexOf("PickerActivity.class") == main.lastIndexOf("PickerActivity.class"),
                "the button and the sheet row share one open method (the chooser code exists once)");
        check(sheet.contains("cb.optionToggled(which)")&& sheet.contains("cb.usbSendClicked()"), "a switch flips the core toggle; the USB sending row opens its dialog");
        check(sheet.contains("cb.allowanceClicked()") && sheet.indexOf("PagesModel.PACED_TOGGLE") > 0 && remembered.contains("userChoseOutputPacedAllowance") && prefs.contains("PACED_ALLOWANCE_US"), "the allowance row opens its dialog; the value is remembered");
        check(remembered.contains("CommonValues.ALLOWANCE_MAX_US, -1)") && remembered.contains("pendingAllowanceUs >= 0) { b.setOutputPacedAllowanceUs(pendingAllowanceUs)"), "no stored allowance leaves the player at its start value (125 ms); a stored 0 (None) is applied");
        check(main.contains("new TopTabs(") && main.contains("TabModel.LABELS") && main.contains("new PagesSheet("), "the main screen builds the tabs and the Pages sheet");
        check(main.contains("TabModel.select(") && !prefs.contains("TabModel") && !prefs.contains("selectedTab") && !prefs.contains("TAB_"), "the selected tab is kept for the run only (Prefs does not know the tab model)");
        // the greyed Synth tab cannot be selected (a tap says why) and is announced as disabled
        // a slider moved by keys or a screen reader gets no touch events: the change must be used and kept there too
        String bar14 = read(new java.io.File(new java.io.File(args[0]).getParentFile(), "PlaybackBar.java").getPath()), clip14 = read(new java.io.File(new java.io.File(args[0]).getParentFile(), "ClipMeterView.java").getPath());
        check(bar14.contains("if (fromUser && !dragging) moved(value);"), "the timeline seeks when moved without a touch");
        check(clip14.contains("if (fromUser && !volumeTracking) kept();"), "the synth volume is saved when changed without a touch");
        String topTabs = read(new java.io.File(new java.io.File(args[0]).getParentFile(), "TopTabs.java").getPath());
        check(topTabs.contains("if (grey[index]) {") && topTabs.contains("GREY_NOTE") && topTabs.indexOf("if (grey[index]) {") < topTabs.indexOf("select(index, true);"),
                "a tap on a greyed tab shows the note and does not select it");
        check(topTabs.contains("info.setEnabled(false)") && topTabs.contains("ACTION_CLICK") && topTabs.contains("return false;"),
                "a greyed tab is announced as disabled and its accessibility click does nothing");
        check(TabModel.synthGreyed(false, false) && !TabModel.synthGreyed(true, false) && !TabModel.synthGreyed(false, true), "the Synth tab is greyed only while no synth is the output");
        // no group headers (the tabs name the groups), the removed controls are gone, the new ones are there
        check(!main.contains("flatSection(") && !main.contains("new Section(") && !main.contains("heading(\""), "the main screen has no group headers (the tabs name the groups)");
        for (String keep : new String[] { "\"Open MIDI...\"", "UiWords.RESET_STATISTICS", "STAT_CAPTIONS", "StableValueText",
                "ClipMeterView", "briefBox(", "\"DIN\"", "Queue length limit",
                "\"Rate model:\"", "UiWords.OVERFLOW + \":\"", "\"Output:\"", "new PlaybackBar(", "new QueueMeterView(", "new AdaptiveColumns(", "SynthBrief.values(",
                "TabModel.SONIVOX", "transport.update()", "transport.setInsets(" })
            check(main.contains(keep), "main screen has " + keep);
        for (String gone : new String[] { "toggleStatDebug", "Layout test", "Open any file", "openAnyButton", "\"Rescan\"", "rescanButton", "Playback options...", "optionsLink", "pressureText" })
            check(!main.contains(gone), "main screen no longer has " + gone);
        check(main.contains("host.rescanOutputs()") && main.contains("resumedBefore"), "no Rescan button: the output list is read again when the screen comes back");
        check(main.contains("showPages()") && main.contains("PagesSheet"), "the playback options are still reached through the Pages sheet");
        check(main.contains("\"org.midibottleneck.bassynth\"") && main.contains("getLaunchIntentForPackage(COMPANION_PACKAGE)")
                && main.contains("contains(\"BASSMIDI\")") && main.contains("companionIsInstalled"),
                "the companion app button: package name, launcher intent, only for the BASSMIDI entry and only when installed");
        check(main.contains("T_RATE_LABEL") && main.contains("\"Rate model:\""), "the label reads Rate model:, not the compact Rate:");
        check(main.contains("N_OCCUPIED") && main.contains("N_LIMIT") && main.contains("N_OVERFLOW_PULSE") && main.contains("queueMeterSmall"),
                "the queue pressure meter is fed with the occupied count, the limit and the overflow pulse, in both copies");
        // the files next to MainActivity: manifest, Ui, ClipMeterView
        java.nio.file.Path dir = Paths.get(args[0]).toAbsolutePath().getParent();
        String manifest = read(dir.resolve("../../../../AndroidManifest.xml").normalize().toString());
        check(manifest.contains("<queries>") && manifest.contains("org.midibottleneck.bassynth"), "the manifest lets the player see the companion app's package");
        String ui = read(dir.resolve("Ui.java").toString()), clip = read(dir.resolve("ClipMeterView.java").toString());
        java.util.regex.Matcher touch = java.util.regex.Pattern.compile("COMPACT_TOUCH = (\\d+)").matcher(ui);
        check(touch.find() && Integer.parseInt(touch.group(1)) >= 40, "compact controls are at least 40 dp high");
        String playbar = read(dir.resolve("PlaybackBar.java").toString());
        java.util.regex.Matcher bar = java.util.regex.Pattern.compile("BAR_DP = (\\d+)").matcher(playbar);
        check(bar.find() && Integer.parseInt(bar.group(1)) >= 40, "the playback bar's buttons are at least 40 dp high");
        for (String keep : new String[] { "\"-5 s\"", "\"+5 s\"", "\"Stop\"", "\"Play\"", "new TempoButton(", "reserveTimes(", "SteadyText.reserveWidth(", "isWide(", "void update()", "void setInsets(", "void drive(", "void dismiss()" })
            check(playbar.contains(keep), "the playback bar has " + keep);
        // the same bar, one class, on the main screen, Analysis, Channels, Track routing and Synth settings; one player
        for (String page : new String[] { "MainActivity", "AnalysisActivity", "ChannelsActivity", "TrackRoutingActivity", "SynthSettingsActivity" }) {
            String src = read(dir.resolve(page + ".java").toString());
            check(src.contains("new PlaybackBar(") && src.contains(".setInsets(") && src.contains(".dismiss()"), page + " builds the playback bar, gives it the window insets and closes its tempo panel on pause");
            check(!src.contains("PlayerHost.get(this)") || src.split("new PlaybackBar\\(").length == 2, page + " has one playback bar");
        }
        check(!playbar.contains("new PlayerBridge") && !playbar.contains("PlayerHost.get("), "the playback bar works on the page's player (it makes no second one)");
        java.util.regex.Matcher row = java.util.regex.Pattern.compile("ROW_DP = (\\d+)").matcher(clip);
        check(row.find() && Integer.parseInt(row.group(1)) >= 20 && Integer.parseInt(row.group(1)) <= 28, "P15: the CLIP box and the level bar are only as high as the CLIP text (20 to 28 dp)");
        check(!clip.contains("Nothing had clipped"), "the \"Nothing had clipped\" message is gone");
        check(clip.contains("LinearGradient") && clip.contains("MeterColors.levelColors"), "the level bar is the colourful one");
        check(main.contains("AnalysisActivity.class") && main.contains("SynthSettingsActivity.class") && main.contains("ChannelsActivity.class")
                && main.contains("TrackRoutingActivity.class") && main.contains("HelpActivity.class") && main.contains("AboutActivity.class"),
                "every page can be opened from the main screen");
        check(!main.contains("showMenu") && !main.contains("MenuBarsButton"), "the old menu is gone");
        // P15: the Synth settings page is the one synth tab (SynthTabView) in a page of its own; its groups come from SynthTabText
        String tabView = read(java.nio.file.Paths.get(args[1]).resolveSibling("SynthTabView.java").toString());
        String tabText = read(java.nio.file.Paths.get(args[1]).resolveSibling("SynthTabText.java").toString());
        // lower headings, tabs and playback bar; what is drawn lower than 40 dp keeps a 40 dp finger area (TouchRoom)
        check(ui.contains("HEADING_BAR = 44;") && read(dir.resolve("PageBar.java").toString()).contains("setMinimumHeight(Ui.dp(a, Ui.HEADING_BAR))"), "every page's heading is 44 dp");
        check(read(dir.resolve("TopTabs.java").toString()).contains("TouchRoom.give(box, all)") && read(dir.resolve("MainActivity.java").toString()).contains("tabs.giveRoom(root)"), "the lower tabs keep their finger area");
        check(playbar.contains("TouchRoom.give(content, timeline)"), "the timeline keeps its finger area");
        check(read(dir.resolve("TouchRoom.java").toString()).contains("Ui.COMPACT_TOUCH"), "the finger area is the shared 40 dp");
        // R1: one shared size for the "?" / reset icons, halfway between the old 32 dp and 40 dp; touch target stays at COMPACT_TOUCH
        String uiSrc = read(java.nio.file.Paths.get(args[1]).resolveSibling("Ui.java").toString());
        String box = read(java.nio.file.Paths.get(args[1]).resolveSibling("EditableValueBox.java").toString());
        check(uiSrc.contains("static final int HELP_ICON = 36;") && 36 == (32 + 40) / 2, "the shared help icon size is 36 dp, halfway between 32 and 40");
        check(uiSrc.contains("static final int COMPACT_TOUCH = 40;") && 36 <= 40, "the touch target stays 40 dp");
        check(box.contains("class CornerTools") && !box.contains("addView(tools") && tabView.contains("EditableValueBox.CornerTools"), "the tapped-box icons are an overlay, not in the box's own layout");
        check(read(java.nio.file.Paths.get(args[1]).resolveSibling("UsbSendDialog.java").toString()).contains("Ui.helpSlot(")
            && read(java.nio.file.Paths.get(args[1]).resolveSibling("ChannelSheet.java").toString()).contains("Ui.helpSlot("), "the menu-option ? buttons use the shared size");
        check(synthPage.contains("new SynthTabView(") && synthPage.contains("new PlaybackBar("), "Synth settings hosts the synth tab and the playback bar");
        for (String caption : new String[] { "UiWords.GROUP_VOICES", "UiWords.GROUP_SOUND", "UiWords.GROUP_QUEUE", "UiWords.GROUP_LOAD", "UiWords.GROUP_EVENT_BUFFER", "UiWords.GROUP_NOT_PLAYED" })   // from the word table
            check(tabText.contains(caption), "synth tab group " + caption);
        check(!tabText.contains("\"LEVEL\"") && !tabText.contains("\"MIDI\""), "the LEVEL and MIDI groups are gone from the synth tab");
        for (String keep : new String[] { "new ClipMeterView(", "\"Open soundfont...\"", "\"Built-in sounds\"", "\"Advanced...\"", "\"Limiter\"", "resetSettings", "Keep up under heavy load", "Show details" })
            check(tabView.contains(keep), "the synth tab has " + keep);
        for (String moved : new String[] { "\"Sound buffer\"", "\"Output\"", "\"Fixed delay\"", "\"When full\"", "\"Emptied by\"" })   // P16: editable on the tab, out of Advanced
            check(tabText.contains(moved) || tabText.contains("UiWords." + moved.replace("\"", "").toUpperCase().replace(' ', '_')), "the synth tab model has the editable box " + moved);
        check(!tabView.contains("Automatic") && !synthPage.contains("Automatic suits"), "the synth tab has no Automatic sound output and no 'Automatic suits' hint");
        check(!tabView.contains("Limit loud passages") && !tabText.contains("Limit loud passages"), "the limiter is called Limiter");

        System.out.println("LayoutHostTest: " + checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}

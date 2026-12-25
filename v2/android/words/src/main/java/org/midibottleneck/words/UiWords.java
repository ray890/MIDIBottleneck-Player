// GENERATED from v2/core/include/midibn/app/ui_words.def by the tool midibn-ui-words-java. DO NOT EDIT BY HAND.
// Change the .def, rebuild the tool, and write this file again: midibn-ui-words-java <this file's path>
// (the core test "ui-words-java" fails when this file and the table differ).
// Licence: GPLv3 core file; the author extends the BASS permission of the companion to it.
package org.midibottleneck.words;

/** The shared word table: names, choice order, units and fixed words of the Android pages and the desktop pages. */
public final class UiWords {
    private UiWords() {}

    /** Bits of the {@code *_FLAGS} constants. */
    public static final int FLAG_RESTARTS = 1, FLAG_WAIT_ONLY = 2, FLAG_DROP_ONLY = 4;

    // names and fixed texts
    public static final String DEFAULT_MARK = " (default)";
    public static final String RESTARTS_SOUND = "restarts sound";
    public static final String USED_ONLY_BY_WAIT = "Used only by Wait";
    public static final String USED_ONLY_BY_DROP = "Used only by the Drop choices";
    public static final String USED_ONLY_WITH_QUEUE_LIMIT = "Used only with Queue limit";
    public static final String NO_LIMIT = "No limit";
    public static final String CUSTOM = "Custom...";
    public static final String SONGS_OWN = "Song's own";
    public static final String NONE_CHOICE = "None";
    public static final String FIXED_DELAY_ONE_BLOCK = "1 block, ~%dms";
    public static final String FIXED_DELAY_BLOCKS = "%d blocks, ~%dms";
    public static final String GROUP_VOICES = "VOICES";
    public static final String GROUP_SOUND = "SOUND";
    public static final String GROUP_QUEUE = "QUEUE";
    public static final String GROUP_LOAD = "LOAD";
    public static final String GROUP_EVENT_BUFFER = "EVENT BUFFER";
    public static final String GROUP_NOT_PLAYED = "NOT PLAYED";
    public static final String GROUP_NOT_PLAYED_QUEUE_PARTS = "NOT PLAYED, QUEUE PARTS";
    public static final String GROUP_CLIP = "CLIP";
    public static final String GROUP_LIMIT = "LIMIT";
    public static final String GROUP_MIDI_IN = "MIDI In";
    public static final String GROUP_ABOUT_SYNTH = "About the synth";
    public static final String SOUND_GAPS = "Sound gaps";
    public static final String SOUND_GAP_REASON = "Why the sound gapped";
    public static final String SLOW_BLOCKS = "Slow blocks";
    public static final String SLOWEST_BLOCK = "Slowest block";
    public static final String RENDER_TIME = "Render time";
    public static final String RENDER_TIME_AVERAGE = "Render time, average";
    public static final String LATE_MESSAGES = "Late messages";
    public static final String LATENESS = "Lateness";
    public static final String NOT_PLAYED = "Not played";
    public static final String NOT_PLAYED_EVENT_BUFFER_FULL = "Not played, event buffer full";
    public static final String NOT_PLAYED_SYNTH_QUEUE_FULL = "Not played, synth queue full";
    public static final String NOT_PLAYED_REFUSED_AFTER_WAITING = "Not played, refused after waiting";
    public static final String NOT_PLAYED_NO_OUTPUT = "Not played, no sound output";
    public static final String NOT_PLAYED_WHILE_STOPPED = "Not played, while stopped";
    public static final String SOUNDING = "Sounding";
    public static final String VOICES = "Voices";
    public static final String MOST_AT_ONCE = "Most at once";
    public static final String NOTES_STOLEN = "Notes stolen";
    public static final String CUT_SHORT = "Cut short";
    public static final String CLIPPED_BLOCKS = "Clipped blocks";
    public static final String LIMITED_BLOCKS = "Limited blocks";
    public static final String PEAK_BEFORE_LIMITER = "Peak before limiter";
    public static final String EVENT_BUFFER = "Event buffer";
    public static final String PLAYER_QUEUE = "Player queue";
    public static final String HELD_BY_SEND_LIMIT = "Held by send limit";
    public static final String HELD_BY_BUSY_SYNTH = "Held by busy synth";
    public static final String QUEUE_FILL = "Queue fill";
    public static final String QUEUE_FILL_OF_HARD_LIMIT = "Queue fill (of hard limit)";
    public static final String SEND_LIMIT_USED = "Send limit used";
    public static final String EVENT_BUFFER_SIZE = "Event buffer size";
    public static final String WAIT_LIMIT = "Wait limit";
    public static final String LATENESS_LIMIT = "Lateness limit";
    public static final String LATENESS_LIMIT_HELP = "Used only with the Drop choices of When full, in the place of the Wait limit.\n\nTicked: a MIDI message that is more than this many milliseconds late is dropped instead of played (and counted), so the sound catches up with the song.\n\nUnticked (the default): no lateness limit; late messages are still played.\n\nPick 50 ms, 100 ms, 200 ms, 500 ms or 1 s, or Custom... for any time from 10 ms to 10 s. It counts at once.";
    public static final String KEEP_BLOCK_ON_TIME = "Keep each audio block on time";
    public static final String KEEP_BLOCK_ON_TIME_HELP = "Keeps the sound on time when there are more messages than the synthesizer can mix in time.\n\nOn: each audio block (about 6 ms of sound) hands messages to the synthesizer only while there is still time left for mixing that block. The first few messages of every block always go, so the song never stops.\n\nWith Wait, the song slows down instead; nothing is skipped and the order is kept.\n\nWith one of the Drop choices, what does not fit stays first in line for the next block; when more is waiting than the synthesizer queue size, your Drop choice drops the extra and counts it under Not played (the \"notes\" choices still end every note).\n\nOff: every message that is due is handed over at once, even when the sound then comes late or breaks up.";
    public static final String WHEN_FULL = "When full";
    public static final String TAKE_EVENTS = "Take events";
    public static final String FIXED_DELAY = "Fixed delay";
    public static final String EXTRA_DELAY = "Extra delay";
    public static final String VOICE_LIMIT = "Voice limit";
    public static final String SOUND_BUFFER = "Sound buffer";
    public static final String OUTPUT = "Output";
    public static final String QUEUE_SIZE = "Queue size";
    public static final String QUEUE_AGE_LIMIT_BOX = "Queue age limit";
    public static final String QUEUE_LIMIT = "Queue limit";
    public static final String OVERFLOW = "Overflow";
    public static final String TOUCH_AND_HOLD = "Touch and hold";
    public static final String REVERB = "Reverb";
    public static final String REVERB_AMOUNT = "Reverb amount";
    public static final String CHORUS_AMOUNT = "Chorus amount";
    public static final String REVERB_DETAILS = "Reverb details";
    public static final String REVERB_TIME = "Reverb time";
    public static final String REVERB_DELAY = "Delay before the reverb";
    public static final String REVERB_LOW_CUT = "Low cut";
    public static final String REVERB_HIGH_CUT = "High cut";
    public static final String STOP_AND_JUMP = "Stop and jump";
    public static final String STOP_AND_JUMP_HELP = "Cut at once: a stop or a jump silences the notes immediately. Let notes fade out: each note ends with its own release. In some modes Pause and a cleared backlog send the same signal, so they follow the same choice.";
    public static final String VOICES_PER_KEY = "Voices per key";
    public static final String VOICES_PER_KEY_HELP = "What happens when a key is struck again while its earlier note still sounds. It works with the built-in sounds and with DLS sound banks, except for sounds that the DLS file itself lets overlap. With an SF2 or SFZ soundfont it does nothing: the notes of one key always ring together.\n\n2 is Sonivox's own limit: from the third strike on, the oldest note of that key is cut.\n\n1 allows one note per key: every new strike cuts the one before. A higher number lets more notes of one key ring together.\n\nNo limit (at first) lets them pile up: louder, and it uses voices faster. Custom takes any whole number from 1 to 65535.";
    public static final String GROUP_PERFORMANCE = "PERFORMANCE";
    public static final String FAST_RELEASE = "Faster release fade";
    public static final String FAST_RELEASE_HELP = "Released notes fade out 4 times faster, so they give their voice back sooner. This saves processor time in dense passages and leaves more voices for new notes, but the tails of notes are shorter (most audible on piano, strings and pads). Off by default. Takes effect at once, also while a song plays.";
    public static final String EVEN_CATCH_UP = "Catch up evenly when behind";
    public static final String EVEN_CATCH_UP_HELP = "When the PC falls behind, notes keep their spacing and the song catches up 25 % faster, instead of piling up. The song sounds a little later until it is back on time (on a slow PC, a tenth of a second or more). Off: late notes are played together as soon as possible.";
    public static final String SONIVOX_MONO = "Mono (faster)";
    public static final String SONIVOX_MONO_HELP = "Plays the built-in synth in mono: no stereo and no reverb, for about 40 to 50 % less processor time. Changing it restarts the synth (playing notes stop). Untouched, it is on only on a 386-class processor.";
    public static final String SONIVOX_RATE16K = "16,000 Hz (faster, duller)";
    public static final String SONIVOX_RATE16K_HELP = "Plays the built-in synth at 16,000 Hz instead of 22,050 Hz: duller treble, for about 25 % less processor time. Changing it restarts the synth (playing notes stop). Untouched, it is on only on a 386 or 486-class processor.";
    public static final String CHEAP_STEAL_WHEN_BEHIND = "Cheaper voice cutting when behind";
    public static final String CHEAP_STEAL_WHEN_BEHIND_HELP = "When every voice is busy and the synth is falling behind (in dense passages), choosing the note to cut takes less work, so the sound stays much closer to real time in big bursts. With \"Least audible\" the quietest note is still cut, but at most a quarter of the voices in one block of sound; further new notes are left out. With the other rules a released note is cut first, else the note held longest. On by default.\n\nOff: the rule chosen under \"Voice cutting\" is always used.";
    public static final String STEAL_RULE = "Voice cutting";
    public static final String STEAL_RULE_LEAST = "Least audible";
    public static final String STEAL_RULE_SONIVOX = "Sonivox original";
    public static final String STEAL_RULE_OLDEST = "Oldest note";
    public static final String STEAL_RULE_QUIETEST = "Quietest";
    public static final String STEAL_RULE_HELP = "Which sounding note is cut when every voice is busy and a new note starts.\n\nLeast audible (default): the quietest note, held or released alike. A note that has only just begun is judged by how loud it is going to be, and a note counts as quieter while a louder one plays the same key on the same channel. The new note starts at once, while the cut one fades out. If the new note would be no louder than the note that would be cut, the new note is not started instead.\n\nSonivox original: Sonivox's own rule, as before MIDIBottleneck changed it. It often cuts notes a moment after they begin, and loud notes as well.\n\nOldest note: the note that started longest ago, held or released, loud or quiet (a note already being silenced still goes first).\n\nQuietest: the quietest note, held or released alike; a note that has only just begun is still cut last.\n\nIn the other three choices a note on the same key as the new note is more likely to be cut.\n\nThis setting takes effect at once, also while playing; it changes nothing while voices are free. While the synth is behind and \"Cheaper voice cutting when behind\" is on, a quicker cut is used instead until it catches up.";
    public static final String WAIT_BLOCK_LIMIT = "Per-block time limit in Wait";
    public static final String WAIT_BLOCK_LIMIT_HELP = "With When full = Wait: each audio block stops handing messages to the synth when its time runs out (the time limit of the Drop choices); the rest waits for the next block, in order, and nothing is skipped. The sound may stay smoother, but the song falls behind instead. Off by default, for testing.\n\nUsed only with When full = Wait while \"Keep each audio block on time\" is off (that box wins while it is on).";
    public static final String SAMPLE_INTERPOLATION = "Sample interpolation";
    public static final String BEST_SAMPLE_QUALITY = "Best sample quality (more processor)";
    public static final String RESET_STATISTICS = "Reset statistics";
    public static final String RESET_COUNTERS = "Reset counters";
    public static final String PAGES_AND_OPTIONS = "Pages and options";
    public static final String PLAYBACK_OPTIONS = "Playback options";
    public static final String MENU_WINDOW = "Window";
    public static final String MENU_PLAYBACK = "Playback";
    public static final String QUEUE_AGE_LIMIT_OPTION = "Limit queue by waiting time (\u00b5s)";
    public static final String SCALE_NOTE_INTERVAL = "Scale note interval by note traffic";
    public static final String CHASE_MIDI_STATE = "Chase MIDI state on Play/Seek";
    public static final String PRESERVE_PLAYBACK_QUEUE = "Preserve playback queue on Pause and Seek";
    public static final String FM_OUTPUT_NAME = "Built-in synth (FM)";
    public static final String FM_PAGE_TITLE = "FM synth";
    public static final String FM_TAB_SOUND = "Sound";
    public static final String FM_TAB_EFFECTS = "Effects";
    public static final String FM_TAB_PERFORMANCE = "Performance";
    public static final String FM_TAB_ADVANCED = "Advanced";
    public static final String FM_TAB_STATISTICS = "Statistics";
    public static final String FM_SOUND_SET = "Sound set";
    public static final String FM_RESTORE_DEFAULTS = "Restore Defaults";
    public static final String FM_GM_RESET = "General MIDI Reset";
    public static final String FM_ENGINE_LOAD = "Engine load";
    public static final String FM_NOT_PLAYING = "not playing";
    public static final String FM_TOO_SLOW = "%d %%  (too slow)";
    public static final String FM_VOICES_NOW = "Voices playing: %1$d of %3$d    Most: %2$d";
    public static final String FM_VOICES_IDLE = "Voices playing: - of %d";
    public static final String FM_MEMORY_WARNING = "Not enough memory for %d notes at once: the limit in force is %d.";

    // choice texts in their shown order, and the index of the default (-1 = none)
    public static final String[] WAIT_LIMIT_CHOICES = { "0.5 s", "1 s", "2 s", "5 s", "10 s", "Custom..." };
    public static final int WAIT_LIMIT_DEFAULT = 2;
    public static final String[] LATENESS_LIMIT_CHOICES = { "50 ms", "100 ms", "200 ms", "500 ms", "1 s", "Custom..." };
    public static final int LATENESS_LIMIT_DEFAULT = -1;
    public static final String[] WHEN_FULL_CHOICES = { "Drop newest events", "Drop oldest events", "Drop newest notes", "Drop oldest notes", "Wait so nothing is missed" };
    public static final int WHEN_FULL_DEFAULT = 1;
    public static final String[] TAKE_EVENTS_CHOICES = { "Immediately", "Per audio block", "Steadily" };
    public static final int TAKE_EVENTS_DEFAULT = 0;
    public static final String[] REVERB_CHOICES = { "Off", "Large hall", "Hall", "Chamber", "Room" };
    public static final int REVERB_DEFAULT = -1;
    public static final String[] STOP_AND_JUMP_CHOICES = { "Cut at once", "Let notes fade out" };
    public static final int STOP_AND_JUMP_DEFAULT = 0;
    public static final String[] VOICES_PER_KEY_CHOICES = { "1", "2", "4", "8", "16", "No limit", "Custom..." };
    public static final int VOICES_PER_KEY_DEFAULT = 5;
    public static final String[] SAMPLE_INTERPOLATION_CHOICES = { "None", "Linear", "Sinc 8 points", "Sinc 16 points" };
    public static final int SAMPLE_INTERPOLATION_DEFAULT = -1;

    // units
    public static final String FIXED_DELAY_UNIT = "ms";
    public static final String EXTRA_DELAY_UNIT = "ms";
    public static final String SOUND_BUFFER_UNIT = "ms";
    public static final String QUEUE_SIZE_UNIT = "messages";
    public static final String QUEUE_AGE_LIMIT_BOX_UNIT = "ms";
    public static final String REVERB_AMOUNT_UNIT = "%";
    public static final String CHORUS_AMOUNT_UNIT = "%";
    public static final String REVERB_TIME_UNIT = "ms";
    public static final String REVERB_DELAY_UNIT = "ms";

    // flags (restarts the sound; applies only in Wait; applies only in the Drop choices)
    public static final int WAIT_LIMIT_FLAGS = 2;
    public static final int LATENESS_LIMIT_FLAGS = 4;
    public static final int SOUND_BUFFER_FLAGS = 1;
    public static final int OUTPUT_FLAGS = 1;
    public static final int QUEUE_SIZE_FLAGS = 4;
    public static final int QUEUE_AGE_LIMIT_BOX_FLAGS = 4;
}

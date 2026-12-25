package org.midibottleneck.player;

import android.content.Intent;

/**
 * The two ways to choose a MIDI file (before, a third button "Other app..." did what the first one does now):
 * (1) {@link #midi}: Android's app chooser for "get a file" (ACTION_GET_CONTENT, openable files) asking for MIDI files
 *     only: the system file picker and every other installed file app that can hand over a file are offered, each asked for
 *     the MIDI types of {@link MidiTypes} (Android filters by type, not by file extension, so a file whose provider labels
 *     it with an odd type is not offered here);
 * (2) {@link #any}: the system picker with every file selectable (the fallback for odd types; the loader rejects files that
 *     are not MIDI with a plain message).
 * The extensions the player reads are listed in {@link MidiTypes}; they are also in the manifest's intent filters for files
 * opened from other apps (Open with, Share), which this class does not touch.
 */
final class FilePicker {
    private FilePicker() { }

    /** App chooser (system file picker and other file apps), MIDI types only. */
    static Intent midi() {
        Intent i = new Intent(Intent.ACTION_GET_CONTENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(MidiTypes.PRIMARY_TYPE);
        i.putExtra(Intent.EXTRA_MIME_TYPES, MidiTypes.TYPES);
        return Intent.createChooser(i, MidiTypes.CHOOSER_TITLE);
    }

    /** System picker, every file selectable. */
    static Intent any() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        return i;
    }
}

package org.midibottleneck.player.picker;

/** Decides which file names the picker shows (the player passes the MIDI extensions of MidiTypes). */
public interface NameFilter {
    boolean accept(String fileName);
}

package org.midibottleneck.player.picker;

/** Where the picker keeps its lists: text by key (the player's Prefs in the app, a map in tests). Must not throw. */
public interface TextStore {
    String get(String key);
    void put(String key, String value);
}

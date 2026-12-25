package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;

/**
 * "Songs in this zip" or "Songs in this file": the songs of a zip that holds several MIDI files, or of a MIDI file
 * that holds several songs, with the loaded one marked and scrolled into view. A tap loads that song, like opening a file. Android's own
 * list of choices: it scrolls, wraps long names, follows the text size and the theme, and a screen reader says which one is chosen.
 */
final class SongListDialog {
    interface Listener { void onChosen(int index, String name); }

    private SongListDialog() { }

    static AlertDialog show(Activity a, String title, final String[] names, int loaded, final Listener listener) {
        return Ui.wholeList(new AlertDialog.Builder(a).setTitle(title)
            .setSingleChoiceItems(names, loaded, new DialogInterface.OnClickListener() {
                @Override public void onClick(DialogInterface d, int which) {
                    d.dismiss();
                    listener.onChosen(which, names[which]);
                }
            })
            .setNegativeButton(android.R.string.cancel, null).show());
    }
}

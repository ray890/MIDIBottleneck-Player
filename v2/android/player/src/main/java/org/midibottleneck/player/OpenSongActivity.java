package org.midibottleneck.player;

import android.app.Activity;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;

/**
 * Where a song opened (ACTION_VIEW, the file in the data) or shared (ACTION_SEND, the file in EXTRA_STREAM) from another app
 * comes in: it has no screen and passes the song on to the one main page. Before, the main page took these itself, and Android
 * then either put a second main page on top of an open Channels page, or, for the song the player had first been started with,
 * only brought the player to the front without opening the song.
 */
public final class OpenSongActivity extends Activity {
    /** The song's address in the start of the main page. */
    static final String SONG = "org.midibottleneck.player.SONG";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        final Uri song = song(getIntent());
        // The same start as from the player's icon: with another one, a later tap on the icon would add a second main page.
        final Intent on = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClass(this, MainActivity.class);
        // CLEAR_TOP: the pages above the main page close, and the song always arrives there
        on.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        // The recent apps list starts a closed player with a start Android kept: the one that made the player's task (Android 9), or
        // the last one. With a song and the right to read it in there, Android refuses it, because that right ends when the player
        // closes: a tap in the list did nothing. So this start without a song goes first, and MainActivity.startPlain repeats it.
        startActivity(on);
        if (song != null) on.putExtra(SONG, song);
        try {
            if (song != null && ContentResolver.SCHEME_CONTENT.equals(song.getScheme())) {   // the right to read the file goes with it
                on.setClipData(ClipData.newRawUri("", song));
                on.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            }
            startActivity(on);
        } catch (SecurityException noRight) {   // the sender gave no right to pass on: the main page says it when the file cannot be read
            on.setClipData(null);
            on.setFlags(on.getFlags() & ~Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(on);
        }
        finish();
    }

    /** The song an open, a share or this page's own start carries, or null. */
    static Uri song(Intent intent) {
        if (intent == null) return null;
        try {
            if (Intent.ACTION_VIEW.equals(intent.getAction())) return intent.getData();
            return intent.getParcelableExtra(Intent.ACTION_SEND.equals(intent.getAction()) ? Intent.EXTRA_STREAM : SONG);
        } catch (RuntimeException ignored) { return null; }
    }
}

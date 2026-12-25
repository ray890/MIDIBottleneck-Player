package org.midibottleneck.player;

import android.content.Context;
import android.content.Intent;
import android.net.Uri;

import java.io.File;

/**
 * The DLS variant of the player's own file picker (PickerActivity with the DLS extra): lists folders and .dls files, with its
 * own last folder, recent files and Faves. The host starts {@link #intent} for a result; {@link PickerActivity#RESULT_OTHER}
 * means "Open any other way..." (the host then shows Android's own document chooser).
 */
final class DlsPicker {
    private DlsPicker() { }

    static final String EXTRA_DLS_MODE = "org.midibottleneck.player.PICKER_DLS";

    static Intent intent(Context context) {
        return new Intent(context, PickerActivity.class).putExtra(EXTRA_DLS_MODE, true);
    }

    /** The chosen file as a file: Uri (read in place, nothing copied), or null when the result carries no path. */
    static Uri result(Intent data) {
        if (data == null) return null;
        String path = data.getStringExtra(PickerActivity.EXTRA_PATH);
        return path == null || path.isEmpty() ? null : Uri.fromFile(new File(path));
    }
}

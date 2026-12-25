package org.midibottleneck.player;

import android.content.Context;

import org.midibottleneck.words.NumberField;

/**
 * The player's number field: the shared touch behaviour ({@link NumberField}: a tap types, a sideways drag scrubs, touch and hold
 * opens the list of common values, Done / Back / a tap outside apply) in the player's look. the behaviour moved to the
 * shared words folder so the BASSMIDI Companion's voice limit box uses the same code; this class keeps only the look.
 */
final class NumberBox extends NumberField {
    NumberBox(Context c, Palette p) {
        super(c);
        Ui.edit(this, p);
    }

    /** The main screen's size: 40 dp high with less padding (still a comfortable touch target). */
    void setCompact() {
        Context c = getContext();
        setMinHeight(Ui.dp(c, Ui.COMPACT_TOUCH));
        setMinimumHeight(Ui.dp(c, Ui.COMPACT_TOUCH));
        setPadding(Ui.dp(c, 10), Ui.dp(c, 4), Ui.dp(c, 10), Ui.dp(c, 4));
    }
}

package org.midibottleneck.words;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.WeakHashMap;

/**
 * Android builds a page again when the phone is turned, dark mode is switched or the text size changes (which of these
 * depends on the page). What was being typed was lost by that, or applied half typed. Both apps keep it here: the text, the cursor and
 * which box or small window it was in; the new page shows the same, still waiting for the user. Nothing is applied by it.
 * <p>
 * A page calls {@link #save} in onSaveInstanceState, {@link #restore} in onCreate and {@link #resume} at the end of onResume. A small
 * window with a typed field calls {@link #dialog} after show(); its page opens it again when {@link #waiting} gives its name.
 */
public final class HalfTyped {
    private static final String NAME = "halfTypedIn", INDEX = "halfTypedIndex", TEXT = "halfTypedText", FROM = "halfTypedFrom", TO = "halfTypedTo", WINDOW = "halfTypedWindow";
    private static final Map<Activity, HalfTyped> PAGES = new WeakHashMap<Activity, HalfTyped>();

    private String window;      // the small window with a typed field that is open, by name
    private java.lang.ref.WeakReference<Dialog> dialog;
    private java.lang.ref.WeakReference<EditText> field;
    private Bundle captured;    // taken early (a window that is closed before the page is saved)
    private Bundle pending;     // to be shown by this page

    private HalfTyped() {}

    private static HalfTyped of(Activity a) {
        HalfTyped h = PAGES.get(a);
        if (h == null) { h = new HalfTyped(); PAGES.put(a, h); }
        return h;
    }

    /** A small window with a typed field was just opened. When it is the one that was open before, it gets the typed text back. */
    public static void dialog(Activity a, String name, Dialog d, EditText f) {
        final HalfTyped h = of(a);
        h.window = name;
        h.dialog = new java.lang.ref.WeakReference<Dialog>(d);
        h.field = new java.lang.ref.WeakReference<EditText>(f);
        final Bundle p = h.pending;
        if (p == null || !name.equals(p.getString(WINDOW))) return;
        h.pending = null;
        put(f, p);
    }

    /** The name of the small window this page has to open again; null = none. */
    public static String waiting(Activity a) {
        final Bundle p = of(a).pending;
        return p == null ? null : p.getString(WINDOW);
    }

    /** Remembers an open small window now, before its page closes it (a number box only while it is typed in). */
    public static void capture(Activity a) {
        final HalfTyped h = of(a);
        final Dialog d = h.dialog == null ? null : h.dialog.get();
        final EditText f = h.field == null ? null : h.field.get();
        if (d == null || f == null || !d.isShowing() || (f instanceof NumberField && !f.hasFocus())) return;
        h.captured = take(f);
        h.captured.putString(WINDOW, h.window);
    }

    public static void save(Activity a, Bundle out) {
        final HalfTyped h = of(a);
        capture(a);
        if (h.captured != null) { out.putAll(h.captured); h.captured = null; return; }
        if (h.pending != null) { out.putAll(h.pending); return; }   // turned again before it was shown
        final View f = a.getCurrentFocus();
        if (!(f instanceof NumberField)) return;
        final List<NumberField> all = boxes(a);
        out.putAll(take((EditText) f));
        out.putInt(INDEX, all.indexOf(f));
        out.putString(NAME, name((NumberField) f));
    }

    public static void restore(Activity a, Bundle saved) {
        if (saved == null || !saved.containsKey(TEXT)) return;
        final Bundle p = new Bundle();
        for (String k : new String[] { NAME, TEXT, WINDOW }) if (saved.containsKey(k)) p.putString(k, saved.getString(k));
        for (String k : new String[] { INDEX, FROM, TO }) if (saved.containsKey(k)) p.putInt(k, saved.getInt(k));
        of(a).pending = p;
    }

    /**
     * The page shows its present values: the box that was typed in gets its text and the cursor back. Not at once: some pages build their
     * boxes again when they know their width, and those of a synth when its figures arrive (looked for every 150 ms, for three seconds at most).
     */
    public static void resume(Activity a) {
        final Bundle p = of(a).pending;
        if (p != null && !p.containsKey(WINDOW)) resume(new java.lang.ref.WeakReference<Activity>(a), 20);
    }

    private static void resume(final java.lang.ref.WeakReference<Activity> page, final int tries) {
        new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
            @Override public void run() {
                final Activity a = page.get();
                if (a == null || a.isFinishing() || a.isDestroyed()) return;
                final HalfTyped h = of(a);
                final Bundle p = h.pending;
                if (p == null) return;
                if (a.getCurrentFocus() instanceof EditText) { h.pending = null; return; }   // the user types already
                final List<NumberField> all = boxes(a);
                final String[] names = new String[all.size()];
                for (int i = 0; i < names.length; i++) names[i] = name(all.get(i));
                final int at = TypedPlace.find(names, p.getString(NAME), p.getInt(INDEX, -1));
                if (at < 0 || !all.get(at).isEnabled() || !all.get(at).isShown()) { if (tries > 1) resume(page, tries - 1); else h.pending = null; return; }
                h.pending = null;
                put(all.get(at), p);
            }
        }, 150);
    }

    /** Runs {@code move}, which takes views out of the page and puts them back elsewhere: the box that is typed in stays typed in, unapplied. */
    public static void whileMoving(Activity a, Runnable move) {
        final View v = a.getCurrentFocus();
        if (!(v instanceof NumberField)) { move.run(); return; }
        final EditText f = (EditText) v;
        final View.OnFocusChangeListener l = f.getOnFocusChangeListener();
        final Bundle p = take(f);
        f.setOnFocusChangeListener(null);
        move.run();
        f.setOnFocusChangeListener(l);
        put(f, p);
        if (!f.hasFocus() && l != null) l.onFocusChange(f, false);   // the box did not get the focus back: typing has ended, as always
    }

    private static String name(NumberField f) { return f.getContentDescription() == null ? "" : f.getContentDescription().toString(); }

    private static List<NumberField> boxes(Activity a) {
        final List<NumberField> out = new ArrayList<NumberField>();
        collect(a.getWindow().getDecorView(), out);
        return out;
    }

    private static void collect(View v, List<NumberField> out) {
        if (v instanceof NumberField) out.add((NumberField) v);
        else if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) collect(((ViewGroup) v).getChildAt(i), out);
    }

    private static Bundle take(EditText f) {
        final Bundle b = new Bundle();
        b.putString(TEXT, f.getText().toString());
        b.putInt(FROM, f.getSelectionStart());
        b.putInt(TO, f.getSelectionEnd());
        return b;
    }

    private static void put(EditText f, Bundle p) {
        if (!f.requestFocus() && f instanceof NumberField) return;   // hidden or gone: its value stays the real one
        final String text = p.getString(TEXT, "");
        if (!text.contentEquals(f.getText())) f.setText(text);
        final int n = f.getText().length();
        f.setSelection(TypedPlace.cursor(p.getInt(FROM), n), TypedPlace.cursor(p.getInt(TO), n));
        keyboard(f, 20);
    }

    /** The keyboard only comes to a window that has the focus, and not at once: looked at every 150 ms, for three seconds at most. */
    private static void keyboard(final EditText f, final int tries) {
        new Handler(Looper.getMainLooper()).postDelayed(new Runnable() {
            @Override public void run() {
                if (!f.hasFocus() || !f.isAttachedToWindow()) { if (tries > 1 && !f.isAttachedToWindow()) keyboard(f, tries - 1); return; }
                if (!f.hasWindowFocus()) { if (tries > 1) keyboard(f, tries - 1); return; }
                final InputMethodManager m = (InputMethodManager) f.getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
                if (m != null) m.showSoftInput(f, InputMethodManager.SHOW_IMPLICIT);
            }
        }, 150);
    }
}

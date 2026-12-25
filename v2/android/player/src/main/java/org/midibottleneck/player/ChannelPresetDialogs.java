package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.content.SharedPreferences;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.midibottleneck.core.PlayerBridge;

import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * The Presets button of the Channels page (item 2): the menu, "Save current as", "Manage saved presets" (rename, delete)
 * and the choice of what applying a preset does with the other forced values. The saved presets and the choice live in the app's
 * preferences; what a preset contains is only ever read and written by the shared core. "Manage saved presets" also imports and exports a preset file, the same text file the
 * Windows player writes and reads (Android's own file pickers, no permission).
 */
final class ChannelPresetDialogs {
    private static final String PREFS = "midibn_channel_presets", KEY_LINES = "channel_presets", KEY_MODE = "channel_preset_mode";

    private static final ChannelPresetStore.Namer NAMER = new ChannelPresetStore.Namer() {
        @Override public String nameOf(String line) { return PlayerBridge.channelsPresetName(line); }
        @Override public String rename(String line, String name) { return PlayerBridge.channelsRenamePreset(line, name); }
    };

    private final Activity activity;
    private final PlayerBridge bridge;
    private final Runnable changed;
    private final SharedPreferences prefs;

    ChannelPresetDialogs(Activity activity, PlayerBridge bridge, Runnable changed) {
        this.activity = activity;
        this.bridge = bridge;
        this.changed = changed;
        this.prefs = activity.getSharedPreferences(PREFS, Activity.MODE_PRIVATE);
    }

    private List<String> lines() { return ChannelPresetStore.parse(prefs.getString(KEY_LINES, ""), NAMER); }

    private void saveLines(List<String> lines) { prefs.edit().putString(KEY_LINES, ChannelPresetStore.join(lines)).apply(); }

    private int mode() { return ChannelPresetStore.cleanMode(prefs.getInt(KEY_MODE, ChannelPresetStore.MODE_RELEASE)); }

    private void toast(String s) { Toast.makeText(activity, s, Toast.LENGTH_LONG).show(); }

    /** The Presets menu. {@code selectionOnly}: channels are selected, so Save records only those. */
    void showMenu(final boolean selectionOnly) {
        final String[] builtin = PlayerBridge.channelsBuiltinPresets();
        final List<String> saved = lines();
        final List<ChannelPresetStore.Entry> rows = ChannelPresetStore.menu(builtin, saved, NAMER, selectionOnly, mode());
        final float density = activity.getResources().getDisplayMetrics().density;
        final int pad = Math.round(20 * density), rowPad = Math.round(14 * density);
        final LinearLayout column = new LinearLayout(activity);
        column.setOrientation(LinearLayout.VERTICAL);
        final AlertDialog[] dialog = new AlertDialog[1];
        final android.util.TypedValue tv = new android.util.TypedValue();
        activity.getTheme().resolveAttribute(android.R.attr.selectableItemBackground, tv, true);
        for (final ChannelPresetStore.Entry e : rows) {
            final TextView row = new TextView(activity);
            row.setText(e.label);
            row.setTextSize(16);
            row.setPadding(pad, rowPad, pad, rowPad);
            row.setMinHeight(Math.round(48 * density));
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setClickable(true);
            row.setFocusable(true);   // Android 6 and 7 do not do this by themselves; the arrow keys passed the rows by
            row.setBackgroundResource(tv.resourceId);
            row.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) {
                    dialog[0].dismiss();
                    switch (e.kind) {
                        case ChannelPresetStore.Entry.BUILTIN: apply(e.index, null); break;
                        case ChannelPresetStore.Entry.USER: apply(-1, saved.get(e.index)); break;
                        case ChannelPresetStore.Entry.SAVE: askSaveName(selectionOnly); break;
                        default: showManage(); break;
                    }
                }
            });
            column.addView(row, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        final View divider = new View(activity);
        divider.setBackgroundColor(0x40808080);
        final LinearLayout.LayoutParams dl = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, Math.round(density)));
        dl.topMargin = rowPad;
        column.addView(divider, dl);
        final TextView heading = new TextView(activity);
        heading.setText(ChannelPresetStore.MODE_HEADING);
        heading.setTextSize(14);
        heading.setPadding(pad, rowPad, pad, 0);
        column.addView(heading, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final RadioGroup group = new RadioGroup(activity);
        group.setOrientation(RadioGroup.VERTICAL);
        for (int i = 0; i < ChannelPresetStore.MODE_LABELS.length; i++) {
            final RadioButton rb = new RadioButton(activity);
            rb.setId(1000 + i);
            rb.setText(ChannelPresetStore.MODE_LABELS[i]);
            rb.setTextSize(16);
            rb.setMinHeight(Math.round(48 * density));
            rb.setPadding(rb.getPaddingLeft(), rowPad / 2, pad, rowPad / 2);
            group.addView(rb, new RadioGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        group.check(1000 + mode());
        group.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override public void onCheckedChanged(RadioGroup g, int id) {
                prefs.edit().putInt(KEY_MODE, ChannelPresetStore.cleanMode(id - 1000)).apply();
            }
        });
        final LinearLayout.LayoutParams gl = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        gl.leftMargin = pad;
        column.addView(group, gl);
        final ScrollView scroll = new ScrollView(activity);
        scroll.addView(column, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        dialog[0] = new AlertDialog.Builder(activity).setTitle("Presets").setView(scroll).setNegativeButton("Close", null).create();
        dialog[0].show();
    }

    private void apply(int builtinIndex, String line) {
        final String error = bridge.channelsApplyPreset(builtinIndex, line, mode());
        if (error != null && !error.isEmpty()) toast(error);
        changed.run();
    }

    private static final String KIND_SAVE = "preset.save", KIND_SAVE_SELECTION = "preset.saveSelection", KIND_RENAME = "preset.rename.";

    /** opens the name window again that was open when the phone was turned; its typed text comes back by itself. */
    void openAgain(String kind) {
        if (KIND_SAVE.equals(kind) || KIND_SAVE_SELECTION.equals(kind)) { askSaveName(KIND_SAVE_SELECTION.equals(kind)); return; }
        if (kind == null || !kind.startsWith(KIND_RENAME)) return;
        final int index = Integer.parseInt(kind.substring(KIND_RENAME.length()));
        final List<String> saved = lines();
        if (index >= 0 && index < saved.size()) rename(index, NAMER.nameOf(saved.get(index)));
    }

    private interface NameReceiver { void got(String name); }

    private void askName(final String kind, String title, String initial, final NameReceiver receiver) {
        final EditText input = new EditText(activity);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT);
        input.setText(initial);
        input.setSelection(initial.length());
        input.setHint("Preset name");
        final int side = Math.round(24 * activity.getResources().getDisplayMetrics().density);
        final FrameLayout holder = new FrameLayout(activity);
        holder.setPadding(side, side / 3, side, 0);
        holder.addView(input, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        final AlertDialog box = new AlertDialog.Builder(activity).setTitle(title).setView(holder).setNegativeButton("Cancel", null)
                .setPositiveButton("OK", new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { receiver.got(input.getText().toString()); }
                }).create();
        box.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        box.show();
        input.requestFocus();
        org.midibottleneck.words.HalfTyped.dialog(activity, kind, box, input);   // the name half typed survives a turn
        input.post(new Runnable() {
            @Override public void run() {
                final InputMethodManager imm = (InputMethodManager) activity.getSystemService(Activity.INPUT_METHOD_SERVICE);
                if (imm != null) imm.showSoftInput(input, InputMethodManager.SHOW_IMPLICIT);
            }
        });
    }

    private void askSaveName(final boolean selectionOnly) {
        askName(selectionOnly ? KIND_SAVE_SELECTION : KIND_SAVE, ChannelPresetStore.saveTitle(selectionOnly), "", new NameReceiver() {
            @Override public void got(String typed) {
                final String clean = PlayerBridge.channelsCleanPresetName(typed);
                final String[] builtin = PlayerBridge.channelsBuiltinPresets();
                final List<String> saved = lines();
                final String problem = ChannelPresetStore.renameProblem(clean, -2, builtin, new ArrayList<String>(), NAMER);
                if (!problem.isEmpty()) { toast(problem); return; }
                final int existing = ChannelPresetStore.savedIndex(clean, saved, NAMER);
                if (existing < 0 && saved.size() >= ChannelPresetStore.MAXIMUM) { toast(ChannelPresetStore.fullMessage()); return; }
                final String line = bridge.channelsCapturePreset(clean);
                if (line == null || line.isEmpty()) { toast("The preset could not be saved."); return; }
                if (existing < 0) { saved.add(line); saveLines(saved); toast("Saved the preset \"" + clean + "\"."); return; }
                new AlertDialog.Builder(activity).setMessage(ChannelPresetStore.replaceQuestion()).setNegativeButton("Cancel", null)
                        .setPositiveButton("Replace", new DialogInterface.OnClickListener() {
                            @Override public void onClick(DialogInterface d, int which) {
                                final List<String> now = lines();
                                final int at = ChannelPresetStore.savedIndex(clean, now, NAMER);
                                if (at >= 0) now.set(at, line); else now.add(line);
                                saveLines(now);
                                toast("Replaced the preset \"" + clean + "\".");
                            }
                        }).show();
            }
        });
    }

    private void showManage() {
        final List<String> saved = lines();
        final AlertDialog.Builder b = new AlertDialog.Builder(activity).setTitle("Saved presets");
        if (saved.isEmpty()) {
            b.setMessage("No presets are saved yet.");
        } else {
            final String[] names = new String[saved.size()];
            for (int i = 0; i < names.length; i++) names[i] = NAMER.nameOf(saved.get(i));
            b.setItems(names, new DialogInterface.OnClickListener() {
                @Override public void onClick(DialogInterface d, int which) { manageOne(which); }
            });
        }
        b.setNeutralButton("Import...", new DialogInterface.OnClickListener() {
            @Override public void onClick(DialogInterface d, int which) { startImport(); }
        }).setPositiveButton("Export...", new DialogInterface.OnClickListener() {
            @Override public void onClick(DialogInterface d, int which) { startExport(); }
        }).setNegativeButton("Close", null).show();
    }

    // ---- Import and export: Android's own file pickers (no permission); the file text is the Windows player's preset file
    private static final int REQUEST_EXPORT = 7411, REQUEST_IMPORT = 7412;
    private boolean exportPending;
    private static final String STATE_EXPORT = "presetsExportPending";

    /**
     * That an export waits for the file picker is kept across a recreation of the screen (a rotation while the picker is open
     * recreates this screen and would otherwise lose it: the picker's answer then found nothing to write). Only the flag is kept;
     * the file text is built again from the stored presets when the picker answers (the whole text in the saved
     * state could come near Android's size limit for it with many long presets). Call from the activity's
     * onSaveInstanceState; {@link #restoreState} from onCreate.
     */
    void saveState(Bundle out) {
        if (exportPending) out.putBoolean(STATE_EXPORT, true);
    }

    void restoreState(Bundle saved) {
        if (saved != null && saved.getBoolean(STATE_EXPORT, false)) exportPending = true;
    }

    private void startExport() {
        if (lines().isEmpty()) { toast(ChannelPresetStore.exportEmptyMessage()); return; }
        exportPending = true;
        try {
            final Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("text/plain")
                    .putExtra(Intent.EXTRA_TITLE, ChannelPresetStore.FILE_NAME);
            activity.startActivityForResult(i, REQUEST_EXPORT);
        } catch (RuntimeException e) { exportPending = false; toast("The file could not be written."); }
    }

    private void startImport() {
        try {
            final Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
            activity.startActivityForResult(i, REQUEST_IMPORT);
        } catch (RuntimeException e) { toast("The file could not be opened."); }
    }

    /** Forwarded from the activity; true when the result was one of ours. */
    boolean onActivityResult(int request, int result, Intent data) {
        if (request != REQUEST_EXPORT && request != REQUEST_IMPORT) return false;
        final boolean wasPending = exportPending;
        if (request == REQUEST_EXPORT) exportPending = false;
        if (result != Activity.RESULT_OK || data == null || data.getData() == null) return true;
        final Uri uri = data.getData();
        if (request == REQUEST_EXPORT) {
            final List<String> saved = lines();   // the presets cannot change while the picker is open
            final String text = wasPending && !saved.isEmpty() ? PlayerBridge.channelsExportPresets(saved.toArray(new String[0])) : null;
            boolean ok = false;
            try (OutputStream out = activity.getContentResolver().openOutputStream(uri, "wt")) {
                if (out != null && text != null) { out.write(text.getBytes(StandardCharsets.UTF_8)); ok = true; }
            } catch (Exception e) { ok = false; }
            toast(ok ? ChannelPresetStore.exportedMessage(saved.size()) : "The file could not be written.");
            return true;
        }
        String got = null;
        try (InputStream in = activity.getContentResolver().openInputStream(uri)) {
            if (in != null) {
                final byte[] whole = ChannelPresetStore.readWhole(in, ChannelPresetStore.MAX_IMPORT_BYTES);
                if (whole == null) { toast(ChannelPresetStore.tooLargeMessage()); return true; }
                got = new String(whole, StandardCharsets.UTF_8);
            }
        } catch (Exception e) { got = null; }
        if (got == null) { toast("The file could not be opened."); return true; }
        final String[] result2 = PlayerBridge.channelsImportPresets(got);
        int bad = 0;
        try { bad = Integer.parseInt(result2[0]); } catch (RuntimeException e) { bad = 0; }
        final List<String> imported = new ArrayList<>();
        for (int i = 1; i < result2.length; i++) imported.add(result2[i]);
        final List<String> saved = lines();
        final int[] counts = ChannelPresetStore.merge(saved, imported, NAMER);
        if (counts[0] + counts[1] > 0) saveLines(saved);
        toast(ChannelPresetStore.importMessage(counts[0], counts[1], counts[2], bad));
        return true;
    }

    private void manageOne(final int index) {
        final List<String> saved = lines();
        if (index < 0 || index >= saved.size()) return;
        final String name = NAMER.nameOf(saved.get(index));
        new AlertDialog.Builder(activity).setTitle(name).setItems(new String[] {"Rename...", "Delete..."}, new DialogInterface.OnClickListener() {
            @Override public void onClick(DialogInterface d, int which) {
                if (which == 0) rename(index, name); else confirmDelete(index, name);
            }
        }).setNegativeButton("Close", null).show();
    }

    private void rename(final int index, String name) {
        askName(KIND_RENAME + index, "Rename the preset", name, new NameReceiver() {
            @Override public void got(String typed) {
                final String clean = PlayerBridge.channelsCleanPresetName(typed);
                final List<String> saved = lines();
                if (index >= saved.size()) return;
                final String problem = ChannelPresetStore.renameProblem(clean, index, PlayerBridge.channelsBuiltinPresets(), saved, NAMER);
                if (!problem.isEmpty()) { toast(problem); return; }
                final String line = NAMER.rename(saved.get(index), clean);
                if (line.isEmpty()) { toast("The preset could not be renamed."); return; }
                saved.set(index, line);
                saveLines(saved);
                toast("Renamed to \"" + clean + "\".");
            }
        });
    }

    private void confirmDelete(final int index, String name) {
        new AlertDialog.Builder(activity).setMessage(ChannelPresetStore.deleteQuestion(name)).setNegativeButton("Cancel", null)
                .setPositiveButton("Delete", new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) {
                        final List<String> saved = lines();
                        if (index < saved.size()) { saved.remove(index); saveLines(saved); }
                    }
                }).show();
    }
}

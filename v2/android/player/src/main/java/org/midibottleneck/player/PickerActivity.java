package org.midibottleneck.player;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.res.TypedArray;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.Spannable;
import android.text.SpannableString;
import android.text.TextWatcher;
import android.text.style.BackgroundColorSpan;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.BaseAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.PopupMenu;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import org.midibottleneck.player.picker.Availability;
import org.midibottleneck.player.picker.Backend;
import org.midibottleneck.player.picker.Crumbs;
import org.midibottleneck.player.picker.DlsNames;
import org.midibottleneck.player.picker.Entries;
import org.midibottleneck.player.picker.Entry;
import org.midibottleneck.player.picker.FileBackend;
import org.midibottleneck.player.picker.FolderState;
import org.midibottleneck.player.picker.NameFilter;
import org.midibottleneck.player.picker.PickerStore;
import org.midibottleneck.player.picker.Search;
import org.midibottleneck.player.picker.SearchRun;
import org.midibottleneck.player.picker.TextStore;
import org.midibottleneck.player.picker.Texts;
import org.midibottleneck.player.picker.Volume;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * The player's own file picker (design option F): tabs Recent / Latest / Faves / Browse, only folders and MIDI files shown, a
 * search over the names in the current folder and below. It reads names, sizes and dates only; a file is read when the main
 * screen opens it, and nothing is ever copied, changed or deleted. The finished choice goes back to MainActivity as a path
 * (EXTRA_PATH); "Open any other way..." goes back as RESULT_OTHER and the main screen then shows Android's own chooser.
 * Without file access (see {@link PickerAccess}) the screen shows only the access explanation.
 * The logic (stores, sorting, search, crumbs, gray states) is in the package picker and host-tested; this class is the screens.
 */
public class PickerActivity extends Activity {
    static final String EXTRA_PATH = "org.midibottleneck.player.PICKED_PATH";
    static final int RESULT_OTHER = RESULT_FIRST_USER;

    private static final char DOT = 0xB7, CHEVRON = 0x203A, ELLIPSIS = 0x2026;
    private static final String SEP = " " + CHEVRON + " ", MID = " " + DOT + " ";
    private static final int TAB_RECENT = 0, TAB_LATEST = 1, TAB_FAVES = 2, TAB_BROWSE = 3;
    private static final String[] TABS = { "Recent", "Latest", "Faves", "Browse" };
    private static final int MAX_RESULTS = 2000;
    private static final NameFilter MIDI_FILTER = new NameFilter() {
        @Override public boolean accept(String n) { return MidiTypes.hasMidiExtension(n); }
    };
    /** DLS variant (see DlsPicker): lists .dls files and keeps its own recent files, Faves and last folder. */
    private boolean dlsMode;
    private NameFilter filter = MIDI_FILTER;

    private String titleText() { return dlsMode ? "Open soundfont" : "Open MIDI file"; }

    // ---- row kinds and actions
    private static final int HEADER = 0, ROW = 1, NOTE = 2;
    private static final int A_NONE = 0, A_FILE = 1, A_FOLDER = 2, A_UP = 3, A_VOLUME = 4, A_OTHER = 5, A_FAVE = 6;
    private static final int TRAIL_NONE = 0, TRAIL_CHEVRON = 1, TRAIL_STAR = 2;

    private static final class Item {
        int type = ROW, action = A_NONE, icon = PickerIcon.NOTE, trailing = TRAIL_NONE;
        CharSequence title = "", sub = "";
        boolean gray;
        String path = "";
        Entry entry;
        long size;
        PickerStore.Place place;
        Runnable onStar;
        String description = "";
    }

    private Palette pal;
    private PickerStore store;
    private Backend backend;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final ExecutorService io = Executors.newFixedThreadPool(2);
    /** Set first in onDestroy: a listing that finishes late must not post work to the shut-down executor. */
    private volatile boolean destroyed;

    private LinearLayout root, bar, tabBox, folderBar, sortBar, searchBar, crumbs, accessPage;
    private TextView title, searchIn, searchStatus, accessNote;
    private Button stopButton, accessSwitchButton;
    private ProgressBar searchProgress;
    private EditText searchEdit;
    private View searchButton, moreButton, accessScroll;
    private ImageStar star;
    private TopTabs tabs;
    private ListView list;
    private final Adapter adapter = new Adapter();
    private final TextView[] chips = new TextView[3];

    private int tab = TAB_RECENT;
    private final FolderState latest = new FolderState(), browse = new FolderState();
    private List<Volume> volumes = new ArrayList<Volume>();
    private boolean volumesLoaded;
    private final Map<String, Integer> gray = new HashMap<String, Integer>();
    private List<Item> items = new ArrayList<Item>();
    private boolean accessShown, searching, dark;
    private String searchAgain;   // the search text to be shown again by a page Android has built anew

    // ---- search state
    private SearchRun search;   // the search running or shown now; null = none (each has its own list and figures, see SearchRun)
    private final List<Item> searchItems = new ArrayList<Item>();
    private String searchRootPath;
    private String searchRootName = "";
    private final Runnable debounce = new Runnable() { @Override public void run() { startSearch(searchEdit.getText().toString()); } };

    /** A tappable star icon (a PickerIcon that knows which star it shows). */
    private static final class ImageStar extends FrameLayout {
        final PickerIcon icon;
        ImageStar(Context c, int colorOn) {
            super(c);
            icon = new PickerIcon(c, PickerIcon.STAR_OFF, colorOn, 24);
            addView(icon, new FrameLayout.LayoutParams(Ui.dp(c, 24), Ui.dp(c, 24), Gravity.CENTER));
        }
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        backToken = BackHook.register(this, new Runnable() { @Override public void run() { handleBack(); } });
        pal = Ui.palette(this);
        dark =pal == Palette.dark();
        dlsMode = getIntent() != null && getIntent().getBooleanExtra(DlsPicker.EXTRA_DLS_MODE, false);
        filter = dlsMode ? DlsNames.FILTER : MIDI_FILTER;
        final Prefs prefs = AppPrefs.get(this);
        store = new PickerStore(new TextStore() {
            @Override public String get(String key) { return prefs.getString(key, null); }
            @Override public void put(String key, String value) { prefs.putString(key, value); }
        }, dlsMode ? DlsNames.KEY_PREFIX : "");
        backend = new FileBackend(new PickerVolumes(this));
        if (saved != null) {
            tab = Math.max(0, Math.min(3, saved.getInt("tab", TAB_RECENT)));
            latest.path = saved.getString("latest");
            browse.path = saved.getString("browse");
            searchAgain = saved.getString("search");
        }
        buildUi();
        Ui.systemBars(this, pal, pal.background);
        if (PickerAccess.granted(this)) showBrowsing(); else showAccess(null);
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putInt("tab", tab);
        if (searching) out.putString("search", searchEdit.getText().toString());   // an open search survives a change to or from dark mode
        else if (searchAgain != null) out.putString("search", searchAgain);
        if (latest.path != null) out.putString("latest", latest.path);
        if (browse.path != null) out.putString("browse", browse.path);
    }

    @Override
    protected void onResume() {
        super.onResume();
        boolean ok = PickerAccess.granted(this);
        if (ok && accessShown) showBrowsing();
        else if (!ok && !accessShown) showAccess(null);
        else if (ok) loadVolumes(new Runnable() { @Override public void run() {
            if (searching) return;
            rebuild();
            if (searchAgain == null) return;
            final String text = searchAgain;
            searchAgain = null;
            enterSearch();
            searchEdit.setText(text);   // the search starts by itself, as after typing
            searchEdit.setSelection(text.length());
        } });
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        BackHook.unregister(this, backToken);
        if (search != null) search.stop();
        ui.removeCallbacksAndMessages(null);
        io.shutdownNow();
        super.onDestroy();
    }

    @Override
    public void onBackPressed() {
        handleBack();
    }

    private Object backToken;

    /** Back leaves a search, else goes up one folder; at the top (a storage root, the storage list) it closes the picker. */
    private void handleBack() {
        if (searching) { exitSearch(); return; }
        FolderState fs = accessShown ? null : folderState();
        String path = fs == null ? null : fs.path;
        String up = path == null ? null : Crumbs.parent(volumes, path);
        switch (BackModel.pickerBack(tab == TAB_BROWSE, path, up, volumes.size())) {
            case BackModel.UP: loadFolder(fs, up); break;
            case BackModel.STORAGE_LIST: fs.leave(); rebuild(); break;
            default: super.onBackPressed();
        }
    }

    // =====================================================================================================  building

    private int dp(float v) { return Ui.dp(this, v); }

    private void buildUi() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(pal.background);

        bar = PageBar.create(this, pal, titleText());
        View back = bar.getChildAt(0);
        title = (TextView) bar.getChildAt(1);
        title.setSingleLine(true);
        title.setEllipsize(android.text.TextUtils.TruncateAt.END);
        back.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { onBackPressed(); }
        });
        searchEdit = new EditText(this);
        Ui.edit(searchEdit, pal);
        searchEdit.setHint("Part of a file name");
        searchEdit.setSingleLine(true);
        searchEdit.setImeOptions(EditorInfo.IME_ACTION_SEARCH);
        searchEdit.setContentDescription("Search text: part of a file name");
        org.midibottleneck.words.NumberField.speak(searchEdit);   // a screen reader hears the text too
        searchEdit.setTextColor(pal.text);
        searchEdit.setHintTextColor(pal.textSecondary);
        searchEdit.setVisibility(View.GONE);
        searchEdit.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) { }
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) { }
            @Override public void afterTextChanged(Editable e) { ui.removeCallbacks(debounce); ui.postDelayed(debounce, 350); }
        });
        searchEdit.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override public boolean onEditorAction(TextView v, int action, android.view.KeyEvent ev) {
                ui.removeCallbacks(debounce);
                startSearch(searchEdit.getText().toString());
                hideKeyboard();
                return true;
            }
        });
        bar.addView(searchEdit, 1, new LinearLayout.LayoutParams(0, WRAP, 1));
        searchButton = iconButton(PickerIcon.SEARCH, "Search file names", new View.OnClickListener() {
            @Override public void onClick(View v) { enterSearch(); }
        });
        moreButton = iconButton(PickerIcon.MORE, "More options", new View.OnClickListener() {
            @Override public void onClick(View v) { showMenu(v); }
        });
        bar.addView(searchButton, new LinearLayout.LayoutParams(dp(44), dp(44)));
        bar.addView(moreButton, new LinearLayout.LayoutParams(dp(44), dp(44)));
        root.addView(bar, new LinearLayout.LayoutParams(MATCH, WRAP));

        tabBox = new LinearLayout(this);
        tabBox.setOrientation(LinearLayout.VERTICAL);
        tabBox.setBackgroundColor(pal.surface);
        tabs = new TopTabs(this, pal, TABS, tab);
        tabs.setListener(new TopTabs.Listener() {
            @Override public void tabSelected(int index) { setTab(index); }
        });
        tabBox.addView(tabs, new LinearLayout.LayoutParams(MATCH, WRAP));
        tabBox.addView(Look.divider(this, pal));
        root.addView(tabBox, new LinearLayout.LayoutParams(MATCH, WRAP));

        // folder bar: crumbs (tappable) and the star
        folderBar = new LinearLayout(this);
        folderBar.setOrientation(LinearLayout.HORIZONTAL);
        folderBar.setGravity(Gravity.CENTER_VERTICAL);
        folderBar.setPadding(dp(Ui.S2), 0, dp(Ui.HALF), 0);
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setHorizontalScrollBarEnabled(false);
        crumbs = new LinearLayout(this);
        crumbs.setOrientation(LinearLayout.HORIZONTAL);
        crumbs.setGravity(Gravity.CENTER_VERTICAL);
        hs.addView(crumbs, new ViewGroup.LayoutParams(WRAP, dp(40)));
        folderBar.addView(hs, new LinearLayout.LayoutParams(0, dp(40), 1));
        star = new ImageStar(this, 0xFFC99A1B);
        star.setClickable(true);
        star.setFocusable(true);
        star.setBackground(selectable());
        star.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { toggleFolderFave(); }
        });
        folderBar.addView(star, new LinearLayout.LayoutParams(dp(40), dp(40)));
        root.addView(folderBar, new LinearLayout.LayoutParams(MATCH, WRAP));

        // sort chips
        sortBar = new LinearLayout(this);
        sortBar.setOrientation(LinearLayout.HORIZONTAL);
        sortBar.setPadding(dp(Ui.S2), 0, dp(Ui.S2), dp(6));
        for (int i = 0; i < 3; i++) {
            final int by = i;
            TextView c = Ui.text(this, pal, Entries.SORT_LABELS[i], Ui.LABEL, true, pal.accentText);
            c.setGravity(Gravity.CENTER);
            c.setMinHeight(dp(32));
            c.setMinWidth(dp(64));
            c.setPadding(dp(14), 0, dp(14), 0);
            c.setClickable(true);
            c.setFocusable(true);
            c.setOnClickListener(new View.OnClickListener() {
                @Override public void onClick(View v) { setSort(by); }
            });
            chips[i] = c;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(WRAP, WRAP);   // (at least 32 dp; higher at a large font size)
            lp.rightMargin = dp(Ui.S1);
            sortBar.addView(c, lp);
        }
        root.addView(sortBar, new LinearLayout.LayoutParams(MATCH, WRAP));

        // search status
        searchBar = new LinearLayout(this);
        searchBar.setOrientation(LinearLayout.VERTICAL);
        searchBar.setPadding(dp(Ui.S2), dp(Ui.S1), dp(Ui.S2), dp(Ui.S1));
        searchIn = Ui.text(this, pal, "", Ui.DETAIL, false, pal.textSecondary);
        searchBar.addView(searchIn, new LinearLayout.LayoutParams(MATCH, WRAP));
        searchProgress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        searchProgress.setIndeterminate(true);
        Ui.progress(searchProgress, pal);
        LinearLayout.LayoutParams pl = new LinearLayout.LayoutParams(MATCH, dp(4));
        pl.topMargin = dp(Ui.S1);
        searchBar.addView(searchProgress, pl);
        LinearLayout statusRow = new LinearLayout(this);
        statusRow.setGravity(Gravity.CENTER_VERTICAL);
        searchStatus = Ui.text(this, pal, "", Ui.DETAIL, false, pal.text);
        statusRow.addView(searchStatus, new LinearLayout.LayoutParams(0, WRAP, 1));
        stopButton = new Button(this);
        stopButton.setText("Stop");
        Ui.compactButton(stopButton, pal, false);
        stopButton.setContentDescription("Stop searching");
        stopButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { if (search != null) search.stop(); }
        });
        statusRow.addView(stopButton, new LinearLayout.LayoutParams(WRAP, WRAP));
        searchBar.addView(statusRow, new LinearLayout.LayoutParams(MATCH, WRAP));
        root.addView(searchBar, new LinearLayout.LayoutParams(MATCH, WRAP));

        // the list (a recycling ListView: only the rows on screen exist)
        list = new ListView(this);
        list.setDivider(new ColorDrawable(pal.outline));
        list.setDividerHeight(1);
        list.setSelector(new ColorDrawable(0x00000000));
        list.setCacheColorHint(0);
        list.setClipToPadding(false);
        list.setBackgroundColor(pal.background);
        list.setAdapter(adapter);
        list.setOnItemClickListener(new android.widget.AdapterView.OnItemClickListener() {
            @Override public void onItemClick(android.widget.AdapterView<?> p, View v, int position, long id) { tapped(adapter.getItem(position)); }
        });
        list.setOnItemLongClickListener(new android.widget.AdapterView.OnItemLongClickListener() {
            @Override public boolean onItemLongClick(android.widget.AdapterView<?> p, View v, int position, long id) { return held(adapter.getItem(position)); }
        });
        // the hold's fill sweeps across the row whose long press opens its menu (held(): a file, a
        // fave or a folder; every other row has no hold)
        HoldFill.attach(list, pal.accent, 0, new HoldFill.Area() {
            @Override public android.graphics.Rect at(float x, float y) {
                final int pos = list.pointToPosition(Math.round(x), Math.round(y));
                if (pos == ListView.INVALID_POSITION || pos >= adapter.getCount()) return null;
                final Item it = adapter.getItem(pos);
                if (it == null || (it.action != A_FILE && it.action != A_FAVE && it.action != A_FOLDER)) return null;
                final View row = list.getChildAt(pos - list.getFirstVisiblePosition());
                return row == null ? null : new android.graphics.Rect(row.getLeft(), row.getTop(), row.getRight(), row.getBottom());
            }
        });
        root.addView(list, new LinearLayout.LayoutParams(MATCH, 0, 1));

        buildAccessPage();
        root.addView(accessScroll, new LinearLayout.LayoutParams(MATCH, 0, 1));

        root.setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override public WindowInsets onApplyWindowInsets(View v, WindowInsets insets) {
                int l, t, r, b;
                if (Build.VERSION.SDK_INT >= 30) {
                    android.graphics.Insets i = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                    l = i.left; t = i.top; r = i.right; b = i.bottom;
                } else {
                    l = insets.getSystemWindowInsetLeft(); t = insets.getSystemWindowInsetTop();
                    r = insets.getSystemWindowInsetRight(); b = insets.getSystemWindowInsetBottom();
                }
                bar.setPadding(l + dp(Ui.HALF), t, r + dp(Ui.S1), 0);
                tabBox.setPadding(l, 0, r, 0);
                folderBar.setPadding(l + dp(Ui.S2), 0, r + dp(Ui.HALF), 0);
                list.setPadding(l, 0, r, b + dp(Ui.S2));
                accessScroll.setPadding(l, 0, r, b);
                return insets;
            }
        });
        setContentView(root);
    }

    private void buildAccessPage() {
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        android.widget.ScrollView sv = new android.widget.ScrollView(this);
        accessScroll = sv;
        accessPage = new LinearLayout(this);
        accessPage.setOrientation(LinearLayout.VERTICAL);
        accessPage.setPadding(dp(Ui.S2), dp(Ui.S2), dp(Ui.S2), dp(Ui.S3));
        sv.addView(accessPage, new ViewGroup.LayoutParams(MATCH, WRAP));
        accessPage.addView(Ui.text(this, pal, "Let the player see your files", Ui.TITLE, true, pal.text), new LinearLayout.LayoutParams(MATCH, WRAP));
        TextView intro = Ui.text(this, pal, "To list your " + (dlsMode ? "sound banks (DLS or SF2)" : "MIDI files") + ", the player needs to read your storage. Nothing else is asked.", Ui.BODY, false, pal.text);
        intro.setPadding(0, dp(Ui.S1), 0, dp(Ui.S2));
        accessPage.addView(intro, new LinearLayout.LayoutParams(MATCH, WRAP));

        boolean page = PickerAccess.usesSettingsPage();
        LinearLayout c1 = card(true);
        c1.addView(Ui.text(this, pal, page ? "All files (recommended)" : "Allow access to files", Ui.HEADING, true, pal.text));
        TextView d1 = Ui.text(this, pal, page
                ? "One switch on Android's \"All files access\" page. Every folder and disk shows up, fast, with no folder asking. Switch it on for this app, then come back here."
                : "Android asks once whether the player may read the files on your phone and SD card. Every folder and disk then shows up, fast.",
                Ui.LABEL, false, pal.textSecondary);
        d1.setPadding(0, dp(Ui.HALF), 0, dp(Ui.S1));
        c1.addView(d1);
        accessSwitchButton = new Button(this);
        accessSwitchButton.setText(page ? "Open the switch" : "Allow access");
        Ui.button(accessSwitchButton, pal, true);
        accessSwitchButton.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { askAccess(); }
        });
        c1.addView(accessSwitchButton, new LinearLayout.LayoutParams(WRAP, WRAP));
        accessNote = Ui.text(this, pal, "", Ui.DETAIL, false, pal.warn);
        accessNote.setPadding(0, dp(Ui.S1), 0, 0);
        accessNote.setVisibility(View.GONE);
        c1.addView(accessNote);
        accessPage.addView(c1, cardParams());

        LinearLayout c2 = card(false);
        c2.addView(Ui.text(this, pal, "Open any other way...", Ui.HEADING, true, pal.text));
        TextView d2 = Ui.text(this, pal, "Android's own file chooser. The player then sees only the one file you pick.", Ui.LABEL, false, pal.textSecondary);
        d2.setPadding(0, dp(Ui.HALF), 0, dp(Ui.S1));
        c2.addView(d2);
        Button other = new Button(this);
        other.setText("Open Android's chooser");
        Ui.button(other, pal, false);
        other.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) { setResult(RESULT_OTHER); finish(); }
        });
        c2.addView(other, new LinearLayout.LayoutParams(WRAP, WRAP));
        accessPage.addView(c2, cardParams());

        TextView promise = Ui.text(this, pal, "The player only reads: it never changes or deletes your files, copies nothing, and reads a file only when you open it. "
                + "It has no internet permission, so it cannot send anything anywhere. Its code is public.", Ui.LABEL, false, pal.textSecondary);
        promise.setPadding(0, dp(Ui.S2), 0, 0);
        accessPage.addView(promise, new LinearLayout.LayoutParams(MATCH, WRAP));
    }

    private LinearLayout card(boolean emphasised) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(Ui.S2), dp(Ui.S2), dp(Ui.S2), dp(Ui.S2));
        c.setBackground(Ui.box(this, pal.surface, emphasised ? pal.accent : pal.outline, emphasised ? 2 : 1, Ui.CARD_RADIUS));
        return c;
    }

    private LinearLayout.LayoutParams cardParams() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(Ui.S2);
        return lp;
    }

    private Drawable selectable() {
        TypedArray ta = obtainStyledAttributes(new int[] { android.R.attr.selectableItemBackgroundBorderless });
        try { return ta.getDrawable(0); } finally { ta.recycle(); }
    }

    private View iconButton(int kind, String description, View.OnClickListener l) {
        FrameLayout f = new FrameLayout(this);
        f.addView(new PickerIcon(this, kind, pal.onBar, 24), new FrameLayout.LayoutParams(dp(24), dp(24), Gravity.CENTER));
        f.setClickable(true);
        f.setFocusable(true);
        f.setBackground(selectable());
        f.setContentDescription(description);
        f.setOnClickListener(l);
        return f;
    }

    // =====================================================================================================  screens

    private void showAccess(String note) {
        accessShown = true;
        searching = false;
        tabBox.setVisibility(View.GONE);
        folderBar.setVisibility(View.GONE);
        sortBar.setVisibility(View.GONE);
        searchBar.setVisibility(View.GONE);
        list.setVisibility(View.GONE);
        accessScroll.setVisibility(View.VISIBLE);
        searchButton.setVisibility(View.GONE);
        moreButton.setVisibility(View.GONE);
        title.setText(titleText());
        boolean blocked = PickerAccess.boxBlocked(this) && note != null;
        if (blocked) accessSwitchButton.setText("Open this app's settings");
        accessNote.setVisibility(note == null ? View.GONE : View.VISIBLE);
        if (note != null) accessNote.setText(note);
    }

    private void showBrowsing() {
        accessShown = false;
        accessScroll.setVisibility(View.GONE);
        list.setVisibility(View.VISIBLE);
        tabBox.setVisibility(View.VISIBLE);
        searchButton.setVisibility(View.VISIBLE);
        moreButton.setVisibility(View.VISIBLE);
        title.setText(titleText());
        loadVolumes(new Runnable() { @Override public void run() {
            if (!searching) setTab(tab);
            else if (searchRootPath == null) startSearch(searchEdit.getText().toString());   // opened before the storage places were known; setTab closed it
        } });
        setTab(tab);
    }

    private void askAccess() {
        if (PickerAccess.usesSettingsPage()) {
            try { startActivity(PickerAccess.allFilesPage(this)); return; } catch (RuntimeException ignored) { }
            try { startActivity(PickerAccess.allFilesList()); return; } catch (RuntimeException ignored) { }
            showAccess("This phone has no \"All files access\" page the player can open.\nDetails: both settings pages are missing. Use \"Open any other way...\".");
        } else if (PickerAccess.boxBlocked(this) && accessNote.getVisibility() == View.VISIBLE) {
            try { startActivity(PickerAccess.appDetails(this)); } catch (RuntimeException ignored) { }
        } else {
            PickerAccess.request(this);
        }
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        if (code != PickerAccess.REQUEST_READ) return;
        if (PickerAccess.granted(this)) showBrowsing();
        else showAccess("Access was not given, so the player cannot list your files.\nDetails: the permission box was refused. You can allow it in this app's settings, or use \"Open any other way...\".");
    }

    private void setTab(int index) {
        if (accessShown) return;
        tab = index;
        if (tabs.selected() != index) tabs.select(index, false);
        if (searching) exitSearch();
        if (tab == TAB_LATEST && latest.path == null) {
            String last = store.lastFolder();
            if (!last.isEmpty()) loadFolder(latest, last);
        } else if (folderState() != null && folderState().mustRead()) {
            // Latest too: after Android rebuilt the screen (dark mode switched, memory needed) its folder was known but not
            // read, and showing it ended the app.
            loadFolder(folderState(), folderState().path);
        }
        if (tab == TAB_RECENT || tab == TAB_FAVES) refreshGray();
        rebuild();
    }

    private void setSort(int by) {
        FolderState fs = tab == TAB_LATEST ? latest : browse;
        fs.sort = by;
        if (fs.entries != null) Entries.sort(fs.entries, by);
        rebuild();
    }

    private FolderState folderState() { return tab == TAB_LATEST ? latest : tab == TAB_BROWSE ? browse : null; }

    // =====================================================================================================  loading

    private void exec(Runnable r) {
        if (destroyed || io.isShutdown()) return;
        try { io.execute(r); } catch (java.util.concurrent.RejectedExecutionException ignored) { }
    }

    private void loadVolumes(final Runnable then) {
        exec(new Runnable() {
            @Override public void run() {
                final List<Volume> v;
                try { v = backend.volumes(); } catch (RuntimeException e) { return; }
                ui.post(new Runnable() {
                    @Override public void run() { if (destroyed) return; volumes = v; volumesLoaded = true; if (then != null) then.run(); }
                });
            }
        });
    }

    private void loadFolder(final FolderState fs, final String path) {
        final int gen = fs.begin(path), sortedBy = fs.sort;
        rebuild();
        exec(new Runnable() {
            @Override public void run() {
                List<Entry> l = null;
                String err = null;
                try {
                    l = backend.list(path, filter);
                    Entries.sort(l, sortedBy);
                } catch (java.io.IOException | RuntimeException e) {
                    err = "The folder cannot be shown.\nDetails: " + (e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage());
                }
                final List<Entry> result = l;
                final String error = err;
                ui.post(new Runnable() {
                    @Override public void run() {
                        if (destroyed || !fs.answered(gen, result, error)) return;
                        if (result != null && fs.sort != sortedBy) Entries.sort(result, fs.sort);   // chosen while the folder was read
                        rebuild();
                        if (result != null) countItems(fs, gen, new ArrayList<Entry>(result));
                    }
                });
            }
        });
    }

    /** Counts what each folder row holds, in the background, for about four seconds at most; the rows fill in as it goes. */
    private void countItems(final FolderState fs, final int gen, final List<Entry> snapshot) {
        if (destroyed || io.isShutdown()) return;
        try { io.execute(new Runnable() {
            @Override public void run() {
                long end = System.nanoTime() + 4_000_000_000L;
                int done = 0;
                for (Entry e : snapshot) {
                    if (!e.dir) continue;
                    if (!fs.current(gen) || System.nanoTime() > end || Thread.currentThread().isInterrupted()) break;
                    try { e.items = backend.list(e.path, filter).size(); } catch (java.io.IOException | RuntimeException ex) { e.items = -1; }
                    if (++done % 20 == 0) ui.post(new Runnable() { @Override public void run() { if (!destroyed && fs.current(gen)) adapter.notifyDataSetChanged(); } });
                }
                ui.post(new Runnable() { @Override public void run() { if (!destroyed && fs.current(gen)) adapter.notifyDataSetChanged(); } });
            }
        }); } catch (java.util.concurrent.RejectedExecutionException ignored) { }
    }

    /** Works out which remembered files and folders are gone or on a disk that is not connected (gray rows). */
    private void refreshGray() {
        final List<PickerStore.Recent> recent = tab == TAB_RECENT ? store.recent() : new ArrayList<PickerStore.Recent>();
        final List<PickerStore.Fave> faves = tab == TAB_FAVES ? store.faves() : new ArrayList<PickerStore.Fave>();
        exec(new Runnable() {
            @Override public void run() {
                List<Volume> v;
                try { v = backend.volumes(); } catch (RuntimeException e) { return; }
                final Map<String, Integer> m = new HashMap<String, Integer>();
                for (PickerStore.Recent r : recent) m.put(r.path, Availability.of(backend, v, r.place, r.path));
                for (PickerStore.Fave f : faves) m.put(f.path, Availability.of(backend, v, f.place, f.path));
                final List<Volume> vols = v;
                ui.post(new Runnable() {
                    @Override public void run() {
                        if (destroyed) return;
                        volumes = vols;
                        volumesLoaded = true;
                        gray.putAll(m);
                        if (!searching && (tab == TAB_RECENT || tab == TAB_FAVES)) rebuild();
                    }
                });
            }
        });
    }

    // =====================================================================================================  list content

    private List<Volume> volumesWith(PickerStore.Place place) {
        List<Volume> v = new ArrayList<Volume>(volumes);
        boolean have = false;
        for (Volume x : volumes) if (x.root.equals(place.root)) have = true;
        if (!have && place.root != null && !place.root.isEmpty()) v.add(place.asVolume());
        return v;
    }

    private static Item header(String text) { Item i = new Item(); i.type = HEADER; i.title = text; return i; }
    private static Item note(String text) { Item i = new Item(); i.type = NOTE; i.title = text; return i; }

    private String fileSub(Entry e) {
        return Entries.sizeText(e.size) + MID + Texts.when(System.currentTimeMillis(), e.modified, TimeZone.getDefault(), Locale.getDefault());
    }

    private void rebuild() {
        if (accessShown) return;
        if (searching) { items = searchItems; adapter.notifyDataSetChanged(); return; }
        List<Item> out = new ArrayList<Item>();
        folderBar.setVisibility(View.GONE);
        sortBar.setVisibility(View.GONE);
        searchBar.setVisibility(View.GONE);
        tabBox.setVisibility(View.VISIBLE);
        if (tab == TAB_RECENT) buildRecent(out);
        else if (tab == TAB_FAVES) buildFaves(out);
        else buildFolder(out, folderState());
        items = out;
        adapter.notifyDataSetChanged();
    }

    private void buildRecent(List<Item> out) {
        List<PickerStore.Recent> recent = store.recent();
        long now = System.currentTimeMillis();
        TimeZone tz = TimeZone.getDefault();
        int lastGroup = -1;
        for (PickerStore.Recent r : recent) {
            int g = Texts.group(now, r.opened, tz);
            if (g != lastGroup) { out.add(header(Texts.GROUP_LABELS[g])); lastGroup = g; }
            Item it = new Item();
            it.action = A_FILE;
            it.path = r.path;
            it.size = r.size;
            it.place = r.place;
            it.title = r.name;
            String dir = r.path.substring(0, Math.max(0, r.path.lastIndexOf('/')));
            Integer st = gray.get(r.path);
            int state = st == null ? Availability.OK : st;
            it.gray = state != Availability.OK;
            it.sub = Crumbs.line(volumesWith(r.place), dir) + MID + Entries.sizeText(r.size) + MID
                    + Texts.when(now, r.opened, tz, Locale.getDefault()) + (it.gray ? MID + Availability.note(state) : "");
            it.description = "File " + r.name + ", " + it.sub + (it.gray ? ", not available" : "");
            out.add(it);
        }
        if (recent.isEmpty()) {
            out.add(note(store.remember() ? "No files yet. Files you open from this picker show up here."
                    : "Remembering recent files is switched off (menu at the top right)."));
        } else {
            out.add(note("Tap a file to open it. Press and hold for: show in folder, add its folder to Faves, remove from the list. "
                    + "A file that has moved, or is on a disk that is not connected, is shown gray."));
        }
    }

    private void buildFaves(List<Item> out) {
        List<PickerStore.Fave> faves = store.faves();
        if (!faves.isEmpty()) out.add(header("Bookmarked folders"));
        for (final PickerStore.Fave f : faves) {
            Item it = new Item();
            it.action = A_FAVE;
            it.path = f.path;
            it.place = f.place;
            it.icon = PickerIcon.FOLDER;
            it.title = f.name;
            Integer st = gray.get(f.path);
            int state = st == null ? Availability.OK : st;
            it.gray = state != Availability.OK;
            String parent = Crumbs.parent(volumesWith(f.place), f.path);
            String where = parent == null ? f.place.label : Crumbs.line(volumesWith(f.place), parent);
            it.sub = where + (it.gray ? MID + Availability.note(state) : "");
            it.trailing = TRAIL_STAR;
            it.description = "Bookmarked folder " + f.name + ", " + it.sub;
            it.onStar = new Runnable() { @Override public void run() { store.removeFave(f.path); rebuild(); } };
            out.add(it);
        }
        if (faves.isEmpty()) out.add(note("No bookmarked folders yet. Open a folder in Browse or Latest and tap the star beside its name."));
        else out.add(note("Tap a folder to browse it. Tap the star to remove it. Press and hold to move it up or down. A folder on a disk that is not connected stays here, gray, and comes back with the disk."));
    }

    private void buildFolder(List<Item> out, FolderState fs) {
        if (tab == TAB_BROWSE && fs.path == null) {
            out.add(header("Storage on this phone"));
            if (!volumesLoaded) out.add(note("Looking for storage" + ELLIPSIS));
            for (Volume v : volumes) {
                Item it = new Item();
                it.action = A_VOLUME;
                it.path = v.root;
                it.icon = PickerIcon.DISK;
                it.title = v.label;
                String space = Entries.spaceText(v);
                it.sub = space.isEmpty() ? Volume.kindName(v.kind) : space;
                it.trailing = TRAIL_CHEVRON;
                it.description = "Storage place " + v.label + ", " + it.sub;
                out.add(it);
            }
            out.add(note("Disks appear here as soon as the phone sees them."));
            Item other = new Item();
            other.action = A_OTHER;
            other.icon = PickerIcon.QUESTION;
            other.title = "Open any other way" + ELLIPSIS;
            other.sub = "Android's own file chooser";
            other.trailing = TRAIL_CHEVRON;
            other.description = "Open any other way: Android's own file chooser";
            out.add(other);
            return;
        }
        if (fs.path == null) {   // Latest with nothing remembered yet
            out.add(note("No folder yet. When you open a file, its folder shows up here the next time."));
            return;
        }
        // folder header: crumbs, star, sort chips
        folderBar.setVisibility(View.VISIBLE);
        sortBar.setVisibility(View.VISIBLE);
        fillCrumbs(fs.path);
        for (int i = 0; i < 3; i++) styleChip(chips[i], i == fs.sort);
        Item up = new Item();
        up.action = A_UP;
        up.icon = PickerIcon.UP;
        up.title = "..";
        up.sub = "Up one folder";
        up.description = "Up one folder";
        out.add(up);
        if (fs.loading) { out.add(note("Listing" + ELLIPSIS)); return; }
        if (fs.error != null) { out.add(note(fs.error)); return; }
        for (Entry e : fs.entries) {
            Item it = new Item();
            it.path = e.path;
            it.title = e.name;
            if (e.dir) {
                it.action = A_FOLDER;
                it.icon = PickerIcon.FOLDER;
                it.trailing = TRAIL_CHEVRON;
                it.entry = e;
            } else {
                it.action = A_FILE;
                it.size = e.size;
                it.sub = fileSub(e);
                it.description = "File " + e.name + ", " + it.sub;
            }
            out.add(it);
        }
        if (fs.entries.isEmpty()) out.add(note(dlsMode ? "No folders or sound banks (DLS or SF2) here." : "No folders or MIDI files here."));
        out.add(note(dlsMode ? "Only folders, DLS sound banks (.dls) and SF2 soundfonts (.sf2) are shown. The star adds this folder to Faves."
                : "Only folders and files the player can open (.mid, .midi, .kar, .rmi, .smf, .zip) are shown. The star adds this folder to Faves."));
    }

    private void styleChip(TextView c, boolean on) {
        c.setBackground(Ui.box(this, on ? pal.accent : pal.tonal, on ? pal.accent : pal.tonal, 0, 18));
        c.setTextColor(on ? pal.onAccent : pal.accentText);
        c.setContentDescription("Sort by " + c.getText() + (on ? ", selected" : ""));
    }

    private void fillCrumbs(final String path) {
        crumbs.removeAllViews();
        List<Volume> v = volumes;
        List<Crumbs.Crumb> parts = Crumbs.of(v, path);
        for (int i = 0; i < parts.size(); i++) {
            final Crumbs.Crumb c = parts.get(i);
            boolean last = i == parts.size() - 1;
            if (i > 0) {
                TextView sep = Ui.text(this, pal, " " + CHEVRON + " ", Ui.LABEL, false, pal.textSecondary);
                sep.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
                crumbs.addView(sep);
            }
            TextView t = Ui.text(this, pal, c.label, Ui.LABEL, !last, last ? pal.text : pal.accentText);
            t.setGravity(Gravity.CENTER_VERTICAL);
            t.setMinHeight(dp(40));
            t.setContentDescription("Folder " + c.label + (last ? ", current" : ", go there"));
            if (!last) {
                t.setClickable(true);
                Ui.keys(t, pal);
                t.setOnClickListener(new View.OnClickListener() {
                    @Override public void onClick(View x) { goTo(c.path); }
                });
            }
            crumbs.addView(t);
        }
        star.icon.setKind(store.isFave(path) ? PickerIcon.STAR_ON : PickerIcon.STAR_OFF);
        star.setContentDescription(store.isFave(path) ? "Remove this folder from Faves" : "Add this folder to Faves");
        final View parent = (View) crumbs.getParent();
        parent.post(new Runnable() { @Override public void run() { ((HorizontalScrollView) parent).fullScroll(View.FOCUS_RIGHT); } });
    }

    private void goTo(String path) {
        FolderState fs = folderState();
        if (fs != null) loadFolder(fs, path);
    }

    private PickerStore.Place placeOf(String path) {
        List<Volume> v = volumes;
        if (v.isEmpty()) { try { v = backend.volumes(); } catch (RuntimeException ignored) { } }
        Volume vol = Crumbs.volumeOf(v, path);
        return vol != null ? new PickerStore.Place(vol.label, vol.root, vol.kind) : new PickerStore.Place("Storage", "/", Volume.INTERNAL);
    }

    private void toggleFolderFave() {
        FolderState fs = folderState();
        if (fs == null || fs.path == null) return;
        boolean now = store.toggleFave(new PickerStore.Fave(fs.path, PickerStore.nameOf(fs.path), placeOf(fs.path)));
        Toast.makeText(this, now ? "Added to Faves." : "Removed from Faves.", Toast.LENGTH_SHORT).show();
        rebuild();
    }

    // =====================================================================================================  taps

    private void tapped(Item it) {
        if (it == null) return;
        switch (it.action) {
            case A_FILE:
                if (it.gray) { Toast.makeText(this, Availability.message(grayState(it.path), false), Toast.LENGTH_LONG).show(); return; }
                openFile(it.path, it.size, it.place);
                break;
            case A_FOLDER: case A_VOLUME:
                goTo(it.path);
                break;
            case A_UP: {
                FolderState fs = folderState();
                if (fs == null || fs.path == null) return;
                String up = Crumbs.parent(volumes, fs.path);
                if (up != null) loadFolder(fs, up);
                else if (tab == TAB_LATEST) { browse.leave(); setTab(TAB_BROWSE); }
                else { fs.leave(); rebuild(); }
                break;
            }
            case A_FAVE:
                if (it.gray) { Toast.makeText(this, Availability.message(grayState(it.path), true), Toast.LENGTH_LONG).show(); return; }
                loadFolder(browse, it.path);
                setTab(TAB_BROWSE);
                break;
            case A_OTHER:
                setResult(RESULT_OTHER);
                finish();
                break;
            default:
                break;
        }
    }

    private int grayState(String path) { Integer s = gray.get(path); return s == null ? Availability.NOT_FOUND : s; }

    private void openFile(String path, long size, PickerStore.Place place) {
        String name = PickerStore.nameOf(path);
        String dir = path.substring(0, Math.max(0, path.lastIndexOf('/')));
        PickerStore.Place p = place != null ? place : placeOf(path);
        store.addRecent(new PickerStore.Recent(path, name, size, System.currentTimeMillis(), p));
        store.setLastFolder(dir);
        Intent result = new Intent();
        result.putExtra(EXTRA_PATH, path);
        setResult(RESULT_OK, result);
        finish();
    }

    private boolean held(final Item it) {
        if (it == null) return false;
        final List<String> labels = new ArrayList<String>();
        final List<Runnable> actions = new ArrayList<Runnable>();
        final String dir = it.path.substring(0, Math.max(0, it.path.lastIndexOf('/')));
        if (it.action == A_FILE) {
            labels.add("Show in folder");
            actions.add(new Runnable() { @Override public void run() { showInFolder(dir); } });
            labels.add(store.isFave(dir) ? "Remove its folder from Faves" : "Add its folder to Faves");
            actions.add(new Runnable() { @Override public void run() {
                store.toggleFave(new PickerStore.Fave(dir, PickerStore.nameOf(dir), it.place != null ? it.place : placeOf(dir)));
                rebuild();
            } });
            if (tab == TAB_RECENT && !searching) {
                labels.add("Remove from the list");
                actions.add(new Runnable() { @Override public void run() { store.removeRecent(it.path); rebuild(); } });
            }
        } else if (it.action == A_FAVE) {
            labels.add("Move up");
            actions.add(new Runnable() { @Override public void run() { store.moveFave(it.path, -1); rebuild(); } });
            labels.add("Move down");
            actions.add(new Runnable() { @Override public void run() { store.moveFave(it.path, 1); rebuild(); } });
            labels.add("Remove from Faves");
            actions.add(new Runnable() { @Override public void run() { store.removeFave(it.path); rebuild(); } });
        } else if (it.action == A_FOLDER) {
            final boolean fave = store.isFave(it.path);
            labels.add(fave ? "Remove from Faves" : "Add to Faves");
            actions.add(new Runnable() { @Override public void run() {
                store.toggleFave(new PickerStore.Fave(it.path, PickerStore.nameOf(it.path), placeOf(it.path)));
                rebuild();
            } });
        }
        if (labels.isEmpty()) return false;
        new AlertDialog.Builder(this).setTitle(it.title)
                .setItems(labels.toArray(new String[0]), new DialogInterface.OnClickListener() {
                    @Override public void onClick(DialogInterface d, int which) { actions.get(which).run(); }
                }).show();
        return true;
    }

    private void showInFolder(String dir) {
        if (searching) exitSearch();
        loadFolder(browse, dir);
        setTab(TAB_BROWSE);
    }

    // =====================================================================================================  menu

    private void showMenu(View anchor) {
        PopupMenu m = new PopupMenu(this, anchor);
        android.view.Menu menu = m.getMenu();
        menu.add(0, 1, 0, "Remember recent files").setCheckable(true).setChecked(store.remember());
        menu.add(0, 2, 1, "Clear recent list");
        menu.add(0, 3, 2, "File access settings");
        menu.add(0, 4, 3, "Open any other way" + ELLIPSIS);
        m.setOnMenuItemClickListener(new PopupMenu.OnMenuItemClickListener() {
            @Override public boolean onMenuItemClick(android.view.MenuItem item) {
                switch (item.getItemId()) {
                    case 1: store.setRemember(!store.remember()); rebuild(); break;
                    case 2:
                        new AlertDialog.Builder(PickerActivity.this).setTitle("Clear recent list")
                                .setMessage("Forget all recently opened files? The files themselves are not touched.")
                                .setPositiveButton("Clear", new DialogInterface.OnClickListener() {
                                    @Override public void onClick(DialogInterface d, int w) { store.clearRecent(); rebuild(); }
                                }).setNegativeButton(android.R.string.cancel, null).show();
                        break;
                    case 3:
                        try { startActivity(PickerAccess.usesSettingsPage() ? PickerAccess.allFilesPage(PickerActivity.this) : PickerAccess.appDetails(PickerActivity.this)); }
                        catch (RuntimeException e) { Toast.makeText(PickerActivity.this, "This phone has no settings page for that.", Toast.LENGTH_LONG).show(); }
                        break;
                    default:
                        setResult(RESULT_OTHER);
                        finish();
                }
                return true;
            }
        });
        m.show();
    }

    // =====================================================================================================  search

    private void enterSearch() {
        if (accessShown) return;
        searching = true;
        FolderState fs = folderState();
        searchRootPath = fs != null ? fs.path : null;   // a folder is open: search it and below; else every storage place
        searchRootName = searchRootPath == null ? "all storage places" : PickerStore.nameOf(searchRootPath);
        tabBox.setVisibility(View.GONE);
        folderBar.setVisibility(View.GONE);
        sortBar.setVisibility(View.GONE);
        searchBar.setVisibility(View.VISIBLE);
        searchProgress.setVisibility(View.GONE);
        stopButton.setVisibility(View.GONE);
        searchButton.setVisibility(View.GONE);
        title.setVisibility(View.GONE);
        searchEdit.setVisibility(View.VISIBLE);
        searchEdit.setText("");
        searchIn.setText(searchRootPath == null ? "in all storage places"
                : "in " + Crumbs.line(volumes, searchRootPath) + " and its folders");
        searchStatus.setText("Type part of a file name. The search looks only at file names.");
        searchItems.clear();
        items = searchItems;
        adapter.notifyDataSetChanged();
        searchEdit.requestFocus();
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) imm.showSoftInput(searchEdit, InputMethodManager.SHOW_IMPLICIT);
    }

    private void exitSearch() {
        if (search != null) search.stop();
        search = null;
        ui.removeCallbacks(debounce);
        searching = false;
        searchBar.setVisibility(View.GONE);
        searchEdit.setVisibility(View.GONE);
        title.setVisibility(View.VISIBLE);
        searchButton.setVisibility(View.VISIBLE);
        hideKeyboard();
        searchItems.clear();
        rebuild();
    }

    private void hideKeyboard() {
        InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null) imm.hideSoftInputFromWindow(searchEdit.getWindowToken(), 0);
    }

    private void startSearch(final String query) {
        if (!searching) return;
        if (search != null) search.stop();
        search = null;
        searchItems.clear();
        if (Search.length(query) == 0) {
            searchProgress.setVisibility(View.GONE);
            stopButton.setVisibility(View.GONE);
            searchStatus.setText("Type part of a file name. The search looks only at file names.");
            adapter.notifyDataSetChanged();
            return;
        }
        final SearchRun run = new SearchRun(query);
        search = run;
        searchProgress.setVisibility(View.VISIBLE);
        stopButton.setVisibility(View.VISIBLE);
        searchStatus.setText("Searching" + ELLIPSIS);
        adapter.notifyDataSetChanged();
        final List<String> roots = new ArrayList<String>();
        if (searchRootPath != null) roots.add(searchRootPath);
        else for (Volume v : volumes) roots.add(v.root);
        final java.util.concurrent.atomic.AtomicBoolean asked = new java.util.concurrent.atomic.AtomicBoolean();   // a look at the news is on its way
        final Runnable look = new Runnable() { @Override public void run() { asked.set(false); flush(run); } };
        Thread t = new Thread(new Runnable() {
            @Override public void run() {
                run.walk(backend, roots, filter, MAX_RESULTS, new Runnable() {
                    @Override public void run() { if (asked.compareAndSet(false, true)) ui.postDelayed(look, 150); }
                });
            }
        }, "picker-search");
        t.setDaemon(true);
        t.start();
    }

    private void flush(SearchRun run) {
        if (destroyed || run != search || !searching) return;
        SearchRun.News n = run.take();
        for (int i = 0; i < n.files.size(); i++) searchItems.add(resultItem(n.files.get(i), n.roots.get(i), run.query));
        String counts = String.format(Locale.getDefault(), "%,d files looked at, %,d found", n.looked, n.found);
        if (n.done) {
            StringBuilder s = new StringBuilder(n.stopped ? "Stopped. " : "Finished. ").append(counts).append('.');
            if (n.capped) s.append(" Showing the first ").append(String.format(Locale.getDefault(), "%,d", MAX_RESULTS)).append("; type more of the name to narrow it down.");
            if (n.skipped > 0) s.append(' ').append(n.skipped).append(n.skipped == 1 ? " folder could not be read and was skipped." : " folders could not be read and were skipped.");
            if (n.found == 0 && !n.stopped) s.append(" No file name holds that text.");
            searchStatus.setText(s);
            searchProgress.setVisibility(View.GONE);
            stopButton.setVisibility(View.GONE);
            if (n.found > 1) sortSearchResults();
        } else {
            searchStatus.setText("Searching" + ELLIPSIS + " " + counts);
        }
        adapter.notifyDataSetChanged();
    }

    private void sortSearchResults() {
        java.util.Collections.sort(searchItems, new java.util.Comparator<Item>() {
            @Override public int compare(Item a, Item b) { return Entries.naturalCompare(a.title.toString(), b.title.toString()); }
        });
    }

    private Item resultItem(Entry e, String rootPath, String query) {
        Item it = new Item();
        it.action = A_FILE;
        it.path = e.path;
        it.size = e.size;
        int at = Search.find(e.name, query);
        SpannableString title = new SpannableString(e.name);
        if (at >= 0) title.setSpan(new BackgroundColorSpan(dark ? 0x66B8860B : 0x99FFE082), at, at + Search.length(query), Spannable.SPAN_EXCLUSIVE_EXCLUSIVE);
        it.title = title;
        String where;
        if (searchRootPath != null) where = Crumbs.relativeFolders(rootPath, e.path, PickerStore.nameOf(rootPath));
        else where = Crumbs.line(volumes, e.path.substring(0, Math.max(0, e.path.lastIndexOf('/'))));
        it.sub = where + MID + Entries.sizeText(e.size);
        it.description = "File " + e.name + ", in " + where + ", " + Entries.sizeText(e.size);
        return it;
    }

    // =====================================================================================================  adapter and rows

    private final class Adapter extends BaseAdapter {
        @Override public int getCount() { return items.size(); }
        @Override public Item getItem(int i) { return i >= 0 && i < items.size() ? items.get(i) : null; }
        @Override public long getItemId(int i) { return i; }
        @Override public int getViewTypeCount() { return 3; }
        @Override public int getItemViewType(int i) { return items.get(i).type; }
        @Override public boolean isEnabled(int i) { return items.get(i).type == ROW; }
        @Override public boolean areAllItemsEnabled() { return false; }

        @Override public View getView(int i, View convert, ViewGroup parent) {
            Item it = items.get(i);
            if (it.type == HEADER) {
                TextView t = convert != null ? (TextView) convert : Look.caption(PickerActivity.this, pal, "");
                t.setText(it.title);
                t.setPadding(dp(Ui.S2), dp(Ui.S2), dp(Ui.S2), dp(Ui.S1));
                t.setBackgroundColor(pal.background);
                return t;
            }
            if (it.type == NOTE) {
                TextView t = convert != null ? (TextView) convert : Ui.text(PickerActivity.this, pal, "", Ui.DETAIL, false, pal.textSecondary);
                t.setText(it.title);
                t.setPadding(dp(Ui.S2), dp(Ui.S1), dp(Ui.S2), dp(Ui.S1));
                t.setBackgroundColor(pal.background);
                return t;
            }
            Row row = convert != null ? (Row) convert : new Row(PickerActivity.this);
            row.bind(it);
            return row;
        }
    }

    private final class Row extends LinearLayout {
        private final FrameLayout tile;
        private PickerIcon icon;
        private final TextView titleView, subView;
        private final FrameLayout trail;
        private PickerIcon trailIcon;
        private Item bound;

        Row(Context c) {
            super(c);
            setOrientation(HORIZONTAL);
            setGravity(Gravity.CENTER_VERTICAL);
            setMinimumHeight(dp(52));
            setPadding(dp(Ui.S2), dp(6), dp(Ui.HALF), dp(6));
            StateListDrawable bg = new StateListDrawable();
            bg.addState(new int[] { android.R.attr.state_pressed }, new ColorDrawable(pal.tile));
            bg.addState(new int[] {}, new ColorDrawable(pal.surface));
            setBackground(bg);
            tile = new FrameLayout(c);
            addView(tile, new LayoutParams(dp(36), dp(36)));
            LinearLayout col = new LinearLayout(c);
            col.setOrientation(VERTICAL);
            titleView = Ui.text(c, pal, "", Ui.VALUE, false, pal.text);
            titleView.setSingleLine(true);
            titleView.setEllipsize(android.text.TextUtils.TruncateAt.MIDDLE);
            subView = Ui.text(c, pal, "", Ui.CAPTION, false, pal.textSecondary);
            subView.setSingleLine(true);
            subView.setEllipsize(android.text.TextUtils.TruncateAt.END);
            col.addView(titleView);
            col.addView(subView);
            LayoutParams lp = new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
            lp.leftMargin = dp(Ui.S2 - 2);
            addView(col, lp);
            trail = new FrameLayout(c);
            addView(trail, new LayoutParams(dp(40), dp(40)));
        }

        void bind(final Item it) {
            bound = it;
            tile.removeAllViews();
            int tint = it.gray ? pal.disabledText : pal.accentText;
            tile.setBackground(Ui.box(getContext(), it.gray ? pal.disabledFill : pal.tonal, pal.tonal, 0, 10));
            icon = new PickerIcon(getContext(), it.icon, tint, 20);
            tile.addView(icon, new FrameLayout.LayoutParams(dp(20), dp(20), Gravity.CENTER));
            titleView.setText(it.title);
            titleView.setTextColor(it.gray ? pal.disabledText : pal.text);
            String sub = it.sub.toString();
            if (it.action == A_FOLDER) {
                sub = it.entry != null ? Entries.itemsText(it.entry.items) : "";
            }
            subView.setText(sub);
            subView.setVisibility(sub.isEmpty() ? View.GONE : View.VISIBLE);
            subView.setTextColor(it.gray ? pal.disabledText : pal.textSecondary);
            trail.removeAllViews();
            trail.setOnClickListener(null);
            trail.setClickable(false);
            trail.setBackground(null);
            trail.setContentDescription(null);
            if (it.trailing == TRAIL_CHEVRON) {
                trail.addView(new PickerIcon(getContext(), PickerIcon.CHEVRON, pal.textSecondary, 18), new FrameLayout.LayoutParams(dp(18), dp(18), Gravity.CENTER));
            } else if (it.trailing == TRAIL_STAR) {
                trail.addView(new PickerIcon(getContext(), PickerIcon.STAR_ON, 0xFFC99A1B, 24), new FrameLayout.LayoutParams(dp(24), dp(24), Gravity.CENTER));
                trail.setClickable(true);
                trail.setFocusable(false);
                trail.setBackground(selectable());
                trail.setContentDescription("Remove " + it.title + " from Faves");
                trail.setOnClickListener(new View.OnClickListener() {
                    @Override public void onClick(View v) { if (bound != null && bound.onStar != null) bound.onStar.run(); }
                });
            }
            setContentDescription(it.description.isEmpty() ? it.title + (sub.isEmpty() ? "" : ", " + sub) : it.description);
        }
    }

}

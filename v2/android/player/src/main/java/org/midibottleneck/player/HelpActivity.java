package org.midibottleneck.player;

import android.app.Activity;
import android.os.Build;
import android.os.Bundle;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.RelativeSizeSpan;
import android.text.style.StyleSpan;
import android.graphics.Typeface;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.midibottleneck.core.PlayerBridge;

/**
 * Help as a list of its topics (design option F): the same eight topics as the desktop players, in their Android wording
 * (HelpPlatform::Android), each a caption that unfolds in place when tapped, the first one open at first. The text is the
 * shared offline Help of the core, shown through its neutral markup (# heading, ## section, - bullet, 1. step, **bold**).
 * Which topics are open is kept for the run of the app only, like the other foldable groups.
 */
public class HelpActivity extends Activity {
    private Palette pal;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        pal = Ui.palette(this);
        final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
        final LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(pal.background);
        // The top bar reaches under the status bar (same look as the main screen); the insets become its padding.
        final LinearLayout bar = PageBar.create(this, pal, "Help");
        root.addView(bar, new LinearLayout.LayoutParams(MATCH, WRAP));
        final ScrollView scroll = new ScrollView(this);
        scroll.setId(Ui.SCROLL_ID);   // the reading place stays when the phone turns
        final LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(page, new ViewGroup.LayoutParams(MATCH, WRAP));
        root.addView(scroll, new LinearLayout.LayoutParams(MATCH, 0, 1));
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
                bar.setPadding(l + Ui.dp(HelpActivity.this, Ui.HALF), t, r + Ui.dp(HelpActivity.this, Ui.S1), 0);
                scroll.setPadding(l, 0, r, 0);
                page.setPadding(0, 0, 0, b + Ui.dp(HelpActivity.this, Ui.S2));
                return insets;
            }
        });

        int count = PlayerBridge.helpTopicCount();
        for (int i = 0; i < count; i++) addTopic(page, i);
        setContentView(root);
        Ui.systemBars(this, pal, pal.background);
    }

    /** One topic: a foldable caption over its text. The text is drawn when the topic is first open. */
    private void addTopic(LinearLayout page, final int topic) {
        final float density = getResources().getDisplayMetrics().density;
        String id = "help.topic." + topic;
        boolean firstTime = !Section.known(id);
        final Section s = new Section(this, pal, id, true);
        s.setHeading(Ui.text(this, pal, PlayerBridge.helpTitle(topic), Ui.HEADING, true, pal.accentText));
        final TextView content = new TextView(this);
        content.setTextSize(Ui.BODY);
        content.setTextColor(pal.text);
        content.setLineSpacing(3 * density, 1f);
        content.setPadding(0, Ui.dp(this, Ui.S1), 0, Ui.dp(this, Ui.S1));
        content.setTextIsSelectable(true);
        s.addView(content, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        s.setOnToggled(new Runnable() {
            @Override public void run() { fill(content, topic, s); }
        });
        if (firstTime && topic != 0) s.setCollapsed(true);   // the first topic starts open, the others closed
        fill(content, topic, s);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = Ui.dp(this, Ui.HALF);
        page.addView(s, lp);
    }

    private void fill(TextView content, int topic, Section s) {
        if (s.isCollapsed() || content.getText().length() > 0) return;
        content.setText(render(PlayerBridge.helpText(topic), pal.accentText));
    }

    /** Draws the neutral help markup with plain spans. */
    static CharSequence render(String markup, int headingColor) {
        SpannableStringBuilder out = new SpannableStringBuilder();
        for (String raw : markup.split("\n")) {
            String line = raw.endsWith("\r") ? raw.substring(0, raw.length() - 1) : raw;
            if (line.trim().isEmpty()) continue;
            int start = out.length();
            boolean bold = false;
            float size = 1f;
            String body = line;
            if (line.startsWith("## ")) { body = line.substring(3); bold = true; size = 1.15f; }
            else if (line.startsWith("# ")) { body = line.substring(2); bold = true; size = 1.35f; }
            else if (line.startsWith("- ")) { body = "• " + line.substring(2); }
            if (!out.toString().isEmpty() && (size > 1f)) out.append('\n');
            start = out.length();
            appendBold(out, body, bold);
            if (size > 1f) {
                out.setSpan(new RelativeSizeSpan(size), start, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
                out.setSpan(new ForegroundColorSpan(headingColor), start, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            }
            out.append('\n');
        }
        return out;
    }

    private static void appendBold(SpannableStringBuilder out, String text, boolean allBold) {
        int i = 0;
        boolean bold = allBold;
        while (i < text.length()) {
            int mark = text.indexOf("**", i);
            if (mark < 0 || text.indexOf("**", mark + 2) < 0 && !bold) mark = -1;   // an unclosed ** is literal text
            String piece = mark < 0 ? text.substring(i) : text.substring(i, mark);
            int s = out.length();
            out.append(piece);
            if (bold) out.setSpan(new StyleSpan(Typeface.BOLD), s, out.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
            if (mark < 0) break;
            if (!allBold) bold = !bold;
            i = mark + 2;
        }
    }
}

package org.midibottleneck.player;

import android.app.Activity;
import android.content.pm.PackageInfo;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;

/**
 * "About and licences": the player's own licence notice and text (GPL version 3), then every library that is inside
 * the app with its licence: Sonivox (Apache 2.0, its NOTICE and licence text come from the asset sonivox-NOTICE.txt of the
 * core module) and the C++ runtime of the Android NDK that is linked into the native code. The GPL text is the repository's
 * LICENSE file, copied into res/raw. Each group collapses with a tap on its heading.
 */
public class AboutActivity extends Activity {
    private static final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT, WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final Palette pal = Ui.palette(this);
        final float density = getResources().getDisplayMetrics().density;
        final int pad = Ui.dp(this, Ui.S2);
        final LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(pal.background);

        final LinearLayout bar = PageBar.create(this, pal, "About and licences");   // design option F: Back arrow and title
        root.addView(bar, new LinearLayout.LayoutParams(MATCH, WRAP));

        final ScrollView scroll = new ScrollView(this);
        scroll.setId(Ui.SCROLL_ID);   // the place in the page stays when the phone turns
        final LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(body, new ViewGroup.LayoutParams(MATCH, WRAP));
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
                bar.setPadding(l + Ui.dp(AboutActivity.this, Ui.HALF), t, r + Ui.dp(AboutActivity.this, Ui.S1), 0);
                body.setPadding(l, Ui.dp(AboutActivity.this, Ui.HALF), r, b + pad);
                return insets;
            }
        });

        String version = "";
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            if (info.versionName != null) version = " " + info.versionName;
        } catch (Exception ignored) { }

        addGroup(body, pal, "about.player", "MIDIBottleneck Player" + version + " (Android)",
                "MIDIBottleneck Player" + version + "\n"
                + "Copyright © 2026 Ray890\n\n"
                + "This program is free software: you can redistribute it and/or modify it under the terms of the GNU General "
                + "Public License, version 3, as published by the Free Software Foundation. Parts of the built-in FM synthesizer "
                + "are under version 3 only, so the whole program is under version 3 (not \"or any later version\").\n\n"
                + "This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the "
                + "implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License "
                + "for more details.\n\n"
                + "The source code is at https://github.com/ray890/MIDIBottleneck-Player\n\n"
                + "The full licence text is in the next group.");
        addGroup(body, pal, "about.gpl", "GNU General Public License, version 3", readRaw(R.raw.license_gpl3), true);
        addGroup(body, pal, "about.libs", "What is inside the app",
                "Libraries that are part of this app:\n\n"
                + "1. Sonivox EAS, the software synthesizer of the Android Open Source Project, with its built-in sound set. "
                + "Licence: Apache License 2.0. Copyright (c) 2004-2006 Sonic Network Inc. It makes the \"" + OutputChoice.SONIVOX_SHOWN + "\" "
                + "output. Its notice and the licence text are in the next group.\n\n"
                + "2. The FM synthesizer, which makes the \"Built-in synth (FM)\" output: the FM synthesizer of this program (Copyright (C) "
                + "2026 Ray890, GNU General Public License, version 3 only), with ports of M-VAVE's FM1 Open (Copyright (c) 2026 "
                + "M-VAVE) that come from Google's music-synthesizer-for-android and Dexed (Copyright 2012, 2013 Google Inc.; "
                + "Copyright 2016-2025 Pascal Gauthier). Those parts are under the Apache License 2.0, or under the GNU General "
                + "Public License, version 3 only, with M-VAVE's linking permission (used here under GPL version 3). The "
                + "FM-1 factory DX7 voices are M-VAVE's, Apache License 2.0. Its sound sets: Sonivox native FM sounds (converted from "
                + "Sonivox's FM sound bank, Copyright (c) 2005 Sonic Network, Inc., Apache License 2.0), DMXOPL by Sneakernets "
                + "(MIT License, adapted), and the Apogee Sound System General MIDI bank (Copyright (C) 1994-1995 Apogee Software, "
                + "Ltd., GPL version 2 or later, used here under version 3). The licence texts are in the next groups. The source "
                + "code is published with the program.\n\n"
                + "3. libc++, the C++ standard library of the Android NDK (LLVM project), linked into the app's native code. "
                + "Licence: Apache License 2.0 with LLVM Exceptions (the Apache 2.0 text is printed in the last group; the "
                + "LLVM Exceptions relax the notice requirements for the compiled form). "
                + "Source: https://libcxx.llvm.org\n\n"
                + "Not part of the app: the Android system libraries it calls (libc, libm, liblog, the native MIDI library), which "
                + "belong to Android itself. The app uses no other third-party library, no Android support library, and no sound "
                + "bank of its own other than Sonivox's and the FM synthesizer's sound sets described above: a DLS sound bank or SF2 soundfont you load is your own file, and the app keeps no copy of it.");
        addGroup(body, pal, "about.sonivox", "Sonivox EAS: notice and Apache License 2.0", readAsset("sonivox-NOTICE.txt"), true);
        addGroup(body, pal, "about.fm", "FM synthesizer: M-VAVE FM1 Open licence and linking permission", readRaw(R.raw.fm_engine_open_licence), true);
        addGroup(body, pal, "about.dmxopl", "DMXOPL: MIT licence and credits",
                readRaw(R.raw.fm_dmxopl_mit) + "\n\n" + readRaw(R.raw.fm_dmxopl_credits), true);
        addGroup(body, pal, "about.apogee", "Apogee Sound System: GNU General Public License, version 2", readRaw(R.raw.fm_apogee_gpl2), true);
        Ui.systemBars(this, pal, pal.background);
        setContentView(root);
    }

    private void addGroup(LinearLayout body, Palette pal, String id, String heading, String text) {
        addGroup(body, pal, id, heading, text, false);
    }

    private void addGroup(LinearLayout body, Palette pal, String id, String heading, String text, boolean startCollapsedFirstTime) {
        boolean firstTime = !Section.known(id);
        Section s = new Section(this, pal, id, true);
        TextView h = Ui.text(this, pal, heading, Ui.HEADING, true, pal.accentText);
        s.setHeading(h);
        TextView t = Ui.text(this, pal, text, Ui.DETAIL, false, pal.text);
        t.setTextIsSelectable(true);
        if ("about.player".equals(id) || "about.libs".equals(id)) {   // (project decision of 11-20): the web addresses can be tapped
            android.text.util.Linkify.addLinks(t, android.text.util.Linkify.WEB_URLS);
            t.setLinkTextColor(pal.accentText);
            t.setMovementMethod(android.text.method.LinkMovementMethod.getInstance());
        }
        t.setLineSpacing(2 * getResources().getDisplayMetrics().density, 1f);
        s.addView(t, new LinearLayout.LayoutParams(MATCH, WRAP));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(MATCH, WRAP);
        p.topMargin = Ui.dp(this, Ui.HALF);
        body.addView(s, p);
        if (startCollapsedFirstTime && firstTime) s.setCollapsed(true);   // the long texts start closed
    }

    private String readRaw(int id) {
        try {
            return read(getResources().openRawResource(id));
        } catch (RuntimeException e) {
            return "The licence text could not be read.";
        }
    }

    private String readAsset(String name) {
        try {
            return read(getAssets().open(name));
        } catch (IOException e) {
            return "The text could not be read.";
        }
    }

    private static String read(InputStream in) {
        try {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[16 * 1024];
            for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
            return new String(out.toByteArray(), "UTF-8");
        } catch (IOException e) {
            return "The text could not be read.";
        } finally {
            try { in.close(); } catch (IOException ignored) { }
        }
    }
}

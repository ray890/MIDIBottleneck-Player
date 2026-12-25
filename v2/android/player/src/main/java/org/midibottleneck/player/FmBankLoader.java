package org.midibottleneck.player;

import android.content.Context;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;

import org.midibottleneck.core.route.FmMidiRoute;

import java.io.File;
import java.io.InputStream;

/**
 * opens the user's bank of FM sounds away from the interface thread (a document may come over the network) and keeps what
 * the FM page says about it. The page looks at {@link #changes()}, so a result also reaches a page made anew by turning the phone.
 */
final class FmBankLoader {
    private FmBankLoader() { }

    private static final Object LOADS = new Object();     // one file at a time is copied and given to the synth
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    private static volatile int run, changes;             // a newer choice of the user makes an older run end without a trace
    private static volatile boolean busy;
    private static volatile String error = "";

    static FmBankStore store(Context context) { return new FmBankStore(new File(context.getFilesDir(), "fmbank"), FmMidiRoute.bankFileMax()); }

    static int changes() { return changes; }
    static boolean isBusy() { return busy; }
    /** Why the last file was not taken, for the page; "" when there is nothing to say. */
    static String error() { return error; }
    static void clearError() { error = ""; }

    /** The user chose another set: a file still being opened is let go. The interface thread, as every call from the page. */
    static void letGo() { run++; busy = false; error = ""; changes++; }

    /** A document from Android's file picker, or null: the remembered copy, read again. */
    static void open(Context context, final Uri document) {
        final Context app = context.getApplicationContext();
        letGo();
        busy = true;
        final int mine = run;
        new Thread(new Runnable() {
            @Override public void run() {
                String problem;
                synchronized (LOADS) {
                    if (mine != run) return;
                    try { problem = document != null ? take(app, document, mine) : FmMidiRoute.loadBankFile(FmMidiRoute.bankFile().path); }
                    catch (RuntimeException e) { problem = "The file could not be read."; }   // a file app can answer with anything
                    catch (OutOfMemoryError e) { problem = "There is not enough free memory to open this file."; }
                }
                final String result = problem;
                MAIN.post(new Runnable() {
                    @Override public void run() {
                        if (result == null) SynthRestore.saveFm(app);
                        if (mine != run) return;
                        busy = false;
                        error = result == null ? "" : result + " The sound set was not changed.";
                        changes++;
                    }
                });
            }
        }, "fm-bank").start();
    }

    private static String take(final Context app, Uri document, final int mine) {
        final String name = DlsLoader.displayName(app, document);
        ParcelFileDescriptor file = null;
        InputStream in = null;
        try {
            try {
                file = app.getContentResolver().openFileDescriptor(document, "r");
                if (file != null) in = new ParcelFileDescriptor.AutoCloseInputStream(file);
            } catch (java.io.FileNotFoundException e) {
                in = null;   // the store says it
            } catch (SecurityException e) {
                return "This app is not allowed to read that file.";
            }
            final FmBankStore store = store(app);
            return store.take(in, file == null ? -1 : file.getStatSize(), name, new FmBankStore.Core() {
                @Override public String load(String path) {
                    if (mine != run) return "Another sound set was chosen.";   // never shown
                    final String problem = FmMidiRoute.loadBankFile(path);
                    if (problem == null) SynthRestore.saveBankFile(app, store.remembered(path));   // before the old copy goes
                    return problem;
                }
            });
        } finally {
            if (in != null) try { in.close(); } catch (java.io.IOException ignored) { }
        }
    }
}

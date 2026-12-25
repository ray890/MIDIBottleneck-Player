package org.midibottleneck.player;

import org.midibottleneck.core.PlayerBridge;

/** Test-only door into the package-private OutputOpener (host tests live in the default package). */
public final class OutputOpenerTestAccess {
    private OutputOpenerTestAccess() {}

    public interface Done { void done(String problem); }

    public static Object create(RouteCatalog catalog) { return new OutputOpener(catalog); }

    public static void request(Object opener, RouteCatalog.Target t, final Done done) {
        ((OutputOpener) opener).request(t, done == null ? null : new OutputOpener.Callback() {
            @Override public void onOpened(RouteCatalog.Target target, String problem) { done.done(problem); }
        });
    }

    public static boolean isReady(Object opener, RouteCatalog.Target t) { return ((OutputOpener) opener).isReady(t); }

    public static PlayerBridge.OutputCatalog forBridge(Object opener) { return ((OutputOpener) opener).forBridge(); }

    public static void shutdown(Object opener) { ((OutputOpener) opener).shutdown(); }

    public static void closeAsync(Object opener, int route) { ((OutputOpener) opener).closeAsync(route); }

    public static boolean isOpening(Object opener, RouteCatalog.Target t) { return ((OutputOpener) opener).isOpening(t); }

    /** The start-up rule: what may be opened ahead of Play. */
    public static Object newChosen() { return new OutputOpener.ChosenOutput(); }

    public static void chose(Object c, String name) { ((OutputOpener.ChosenOutput) c).chose(name); }

    public static void choseNone(Object c) { ((OutputOpener.ChosenOutput) c).choseNone(); }

    public static boolean mayWarm(Object c, RouteCatalog.Target t) { return ((OutputOpener.ChosenOutput) c).mayWarm(t); }
}

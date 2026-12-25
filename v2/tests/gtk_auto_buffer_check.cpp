// the box "Automatic" beside Sound buffer on the Linux Player's Sonivox page, with the real page, synth and settings file
// and a made-up sound card that runs dry every two seconds. Needs a display (Xvfb). Links with midibn-gtk's objects, less main and synth_page.
//   gtk_auto_buffer_check raise|off|again PICTURE.png [scale]     MIDIBN_SYNTHS_INI names the settings file
//   gtk_auto_buffer_check MODE PICTURE.png SCALE fm        the same on the FM synth's page
//   raise: ticks the box; the number goes to 60 ms and the file has both. off: the same gaps, box off: nothing changes. again: what a new
//   start shows after "raise". Exit 0 pass, 1 a check failed, 2 could not run.
#include "synth_page.cpp"
#include "fmsynth.h"
#include <unistd.h>

using namespace midibn;
using namespace midibn::gtkui;

static std::atomic<bool> g_dry{false};
struct DryCard : synths::SimulatedPcmDevice {
    long writable() override { return g_dry.exchange(false) ? -EPIPE : SimulatedPcmDevice::writable(); }
};

static void spin(int ms)
{
    const gint64 end = g_get_monotonic_time() + ms * 1000ll;
    while (g_get_monotonic_time() < end) { while (gtk_events_pending()) gtk_main_iteration(); g_usleep(5000); }
}

template <class F> static void each(GtkWidget* w, const F& f)
{
    f(w);
    if (!GTK_IS_CONTAINER(w)) return;
    GList* l = gtk_container_get_children(GTK_CONTAINER(w));
    for (GList* c = l; c; c = c->next) each(GTK_WIDGET(c->data), f);
    g_list_free(l);
}

int main(int argc, char** argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";
    const char* ini_file = std::getenv("MIDIBN_SYNTHS_INI");
    if (argc < 3 || (mode != "raise" && mode != "off" && mode != "again") || !ini_file) { std::printf("NOT RUN: raise|off|again PICTURE, MIDIBN_SYNTHS_INI\n"); return 2; }
    if (!gtk_init_check(&argc, &argv)) { std::printf("NOT RUN: no display\n"); return 2; }
    const int scale = argc > 3 ? std::atoi(argv[3]) : 100;
    ScaleStyle::instance().set_percent(scale);
    int bad = 0;
    const auto check = [&](bool ok, const std::string& what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str()); if (!ok) ++bad; };
    app::PlayerEnvironment env;
    SynthUi& ui = SynthUi::get();
    ui.install(env, false, "");
    const bool is_fm = argc > 4 && std::string(argv[4]) == "fm";
    const std::string part = is_fm ? "fm." : "sonivox.";
    synths::FmLinuxOutput& fm = st().fm;
    const std::string buffer_key = is_fm ? synths::fm_detail::key_of(synths::kFmBufferMs) : "sonivox.buffer_ms";
    ui.set_selected_output(is_fm ? synths::FmLinuxOutput::output_name() : SynthUi::output_name());
    SonivoxLinuxOutput& sv = st().sonivox;
    synths::SynthMidiOutput& out = is_fm ? static_cast<synths::SynthMidiOutput&>(fm) : sv;
    const auto card = [] { return std::unique_ptr<synths::PcmDevice>(new DryCard); };
    if (is_fm) fm.set_device_factory(card); else sv.sink().set_device_factory(card);
    if (!out.open(is_fm ? 0 : kSonivoxId).ok()) { std::printf("NOT RUN: the synth does not open\n"); return 2; }
    GtkWidget* parent = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    if (is_fm) ui.show_fm_page(parent); else ui.show_page(parent);
    spin(1500);
    GtkWidget *box = nullptr, *page = is_fm ? fm_page_window() : ui.page_window();
    std::string number;
    const auto look = [&] {
        number.clear();
        box = nullptr;   // (FM: the entry right before the box)
        each(page, [&](GtkWidget* w) {
            const char* n = atk_object_get_name(gtk_widget_get_accessible(w));
            if (GTK_IS_TOGGLE_BUTTON(w) && n && std::string(n) == "Automatic sound buffer") box = w;
            if (GTK_IS_ENTRY(w) && (is_fm ? box == nullptr && !GTK_IS_SPIN_BUTTON(w) : n && std::string(n) == "Sound buffer")) number = gtk_entry_get_text(GTK_ENTRY(w));
        });
    };
    look();
    if (GtkWidget* tabs = box && is_fm ? gtk_widget_get_ancestor(box, GTK_TYPE_NOTEBOOK) : nullptr) {   // its tab to the front
        for (int i = 0; i < gtk_notebook_get_n_pages(GTK_NOTEBOOK(tabs)); ++i) if (gtk_widget_is_ancestor(box, gtk_notebook_get_nth_page(GTK_NOTEBOOK(tabs), i))) gtk_notebook_set_current_page(GTK_NOTEBOOK(tabs), i);
        spin(300);
    }
    if (!box) { std::printf("FAIL no box \"Automatic\" on the page\n"); return 1; }
    const auto file = [&](const std::string& key) { IniFile i; i.load(ini_file); return i.get(key); };
    const std::string at_first = is_fm ? "60" : "40", raised = is_fm ? "90" : "60";   // each synth's own default, and one step more
    const bool ticked = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(box)) != FALSE;
    if (mode == "again") {
        check(ticked && number == raised + " ms", "after a restart the box is ticked, the number is " + number);
    } else {
        check(!ticked && number == at_first + " ms", "at first the box is not ticked, the number is " + number);
        if (mode == "raise") gtk_button_clicked(GTK_BUTTON(box));
        out.send_short(0x000013C0u);
        out.send_short(0x00643C90u);
        spin(500);
        for (int i = 0; i < 5; ++i) { spin(2000); g_dry = true; }
        spin(1800);
        look();
        const std::string want = mode == "raise" ? raised : at_first;
        fmsynth_stats_t fs;
        const uint64_t dry = is_fm ? fm.sound_dropouts() : sv.live().underruns;
        check(is_fm ? fmsynth_stats(&fs) == 0 && fs.voices > 0 : sv.live().s.voices > 0, "the note sounds");
        if (mode == "off") check(dry >= 5, "sound gaps counted: " + std::to_string(dry));
        check(number == want + " ms", "after the gaps the page's number is " + number);
        if (mode == "raise") check(file(buffer_key) == want && file(part + "auto_buffer") == "1", "the file has " + file(buffer_key) + " and " + file(part + "auto_buffer"));
        else check(file(part + "auto_buffer") != "1" && file(buffer_key) != raised, "the file has no raise");
    }
    if (GtkWidget* view = gtk_widget_get_ancestor(box, GTK_TYPE_SCROLLED_WINDOW)) {   // the row into sight (at 50 % the window is low)
        int bx = 0, by = 0;
        gtk_widget_translate_coordinates(box, gtk_bin_get_child(GTK_BIN(view)), 0, 0, &bx, &by);
        GtkAdjustment* a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(view));
        if (by + 60 > gtk_adjustment_get_value(a) + gtk_adjustment_get_page_size(a)) gtk_adjustment_set_value(a, gtk_adjustment_get_value(a) + by - 40);
        spin(300);
    }
    cairo_surface_t* pic = cairo_image_surface_create(CAIRO_FORMAT_RGB24, gtk_widget_get_allocated_width(page), gtk_widget_get_allocated_height(page));
    cairo_t* c = cairo_create(pic);
    gtk_widget_draw(page, c);
    cairo_destroy(c);
    check(cairo_surface_write_to_png(pic, argv[2]) == CAIRO_STATUS_SUCCESS, std::string("picture ") + argv[2]);
    cairo_surface_destroy(pic);
    // no words cut: the box has the room it asks for and lies inside the window
    GtkRequisition least; gtk_widget_get_preferred_size(box, &least, nullptr);
    int x = 0, y = 0; gtk_widget_translate_coordinates(box, page, 0, 0, &x, &y);
    const int wide = gtk_widget_get_allocated_width(box);
    check(wide >= least.width && x + wide <= gtk_widget_get_allocated_width(page), "at " + std::to_string(scale) + " % the box is " + std::to_string(wide) + " wide of " + std::to_string(least.width) + ", ends at " + std::to_string(x + wide) + " of " + std::to_string(gtk_widget_get_allocated_width(page)));
    ui.close_page();
    out.close();
    std::fflush(stdout);
    _exit(bad ? 1 : 0);
}

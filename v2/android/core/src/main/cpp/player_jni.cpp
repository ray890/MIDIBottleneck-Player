// JNI bridge of the Android player (work item U13). Java side: org.midibottleneck.core.PlayerBridge.
//
// Owns one midibn::app::PlayerController (the portable app layer: it does all the thinking, as on Windows and Linux).
// Everything here is a thin translation:
//   * the file comes in as a file descriptor (Android's file picker hands out content addresses, no paths);
//   * the output is a RoutedOutput (routed_output.h): device list and open go to the Java catalog, every send goes
//     straight to the native route output (no JNI call per message);
//   * the view of the controller leaves as ONE snapshot per refresh (a long[] and a String[] filled in one call).
//
// Threading: every call that touches the controller comes from the Android main thread (the controller's contract).
// The engine and the loader call wake_ui from their own threads; that calls PlayerBridge.onNativeWake(), which posts
// to the main thread, which calls nativePump().
#include <jni.h>

#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <utility>
#include <mutex>
#include <string>
#include <vector>

#include "linux_platform.h"
#include "midibn/app/analysis_resolution.h"
#include "midibn/app/analysis_summary.h"
#include "midibn/app/analysis_window_model.h"
#include "channels_adjust.h"
#include "midibn/app/channel_navigation.h"
#include "midibn/app/channel_session.h"
#include "midibn/app/display_pacing_shell.h"
#include "midibn/app/error_text.h"
#include "midibn/app/help_text.h"
#include "midibn/app/player_controller.h"
#include "midibn/app/rate_model.h"
#include "midibn/app/routing_dialog_model.h"
#include "midibn/app/routing_plain_view.h"
#include "midibn/format/display_format.h"
#include "midibn/midi_input.h"
#include "midibn/midi_output.h"
#include "midibn/null_output.h"
#include "midibn/platform.h"
#include "midibn/sysex_assembler.h"
#include "midi_byte_parser.h"
#include "routed_output.h"
#include "fm_route_target.h"
#include "sonivox_route_target.h"
#include "utf8_text.h"
#include "midibn/app/live_input.h"

namespace {

using midibn::platform::OutputErrorKind;
using midibn::platform::OutputStatus;

// ------------------------------------------------------------------------------------------------------ JNI helpers

JavaVM* g_vm = nullptr;
pthread_key_t g_detach_key;
pthread_once_t g_key_once = PTHREAD_ONCE_INIT;

void detach_at_thread_exit(void*) {
    if (g_vm) g_vm->DetachCurrentThread();
}
void make_key() { pthread_key_create(&g_detach_key, detach_at_thread_exit); }

// The JNIEnv of the calling thread; a native thread (engine, loader) is attached once and detached when it exits.
JNIEnv* env_for_thread() {
    if (!g_vm) return nullptr;
    JNIEnv* env = nullptr;
    if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return env;
    pthread_once(&g_key_once, make_key);
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
    pthread_setspecific(g_detach_key, g_vm);   // non-null value: the destructor runs at thread exit
    return env;
}

bool clear_exception(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

// UTF-8 (the core's text) to a Java string without NewStringUTF (which mishandles 4-byte sequences: utf8_text.h).
jstring to_java(JNIEnv* env, const std::string& text) {
    const std::u16string u = midibn::android::utf8_to_utf16(text);
    return env->NewString(reinterpret_cast<const jchar*>(u.data()), static_cast<jsize>(u.size()));
}

// UTF-16 text of the core (CR removed: the phone shows plain line breaks) to a Java string.
jstring to_java16(JNIEnv* env, const std::u16string& text) {
    std::vector<jchar> out;
    out.reserve(text.size());
    for (char16_t c : text) if (c != u'\r') out.push_back(static_cast<jchar>(c));
    return env->NewString(out.data(), static_cast<jsize>(out.size()));
}

std::string from_java(JNIEnv* env, jstring s) {
    if (!s) return std::string();
    const jsize len = env->GetStringLength(s);
    const jchar* chars = env->GetStringChars(s, nullptr);
    std::string out;
    out.reserve(static_cast<size_t>(len));
    for (jsize i = 0; i < len; ++i) {
        uint32_t c = chars[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < len && chars[i + 1] >= 0xDC00 && chars[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (chars[i + 1] - 0xDC00);
            ++i;
        }
        if (c < 0x80) out.push_back(static_cast<char>(c));
        else if (c < 0x800) { out.push_back(static_cast<char>(0xC0 | (c >> 6))); out.push_back(static_cast<char>(0x80 | (c & 0x3F))); }
        else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    env->ReleaseStringChars(s, chars);
    return out;
}

// ------------------------------------------------------------------------------------------------ files from a descriptor

// A byte source over a duplicate of a descriptor the file picker handed out (pread when it is a regular file; a pipe
// or other stream is read into memory once).
class FdSource : public midibn::platform::ByteSource {
public:
    FdSource(int fd, int64_t size) : fd_(fd), size_(size) {}
    explicit FdSource(std::vector<uint8_t> bytes) : fd_(-1), size_(static_cast<int64_t>(bytes.size())), bytes_(std::move(bytes)) {}
    ~FdSource() override { if (fd_ >= 0) ::close(fd_); }
    int64_t size() const override { return size_; }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override {
        if (offset < 0 || offset >= size_) return 0;
        count = static_cast<size_t>(std::min<int64_t>(static_cast<int64_t>(count), size_ - offset));
        if (fd_ < 0) {
            std::memcpy(buffer, bytes_.data() + offset, count);
            return count;
        }
        size_t done = 0;
        while (done < count) {
            const ssize_t n = ::pread(fd_, buffer + done, count - done, static_cast<off_t>(offset + static_cast<int64_t>(done)));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += static_cast<size_t>(n);
        }
        return done;
    }

private:
    int fd_;
    int64_t size_;
    std::vector<uint8_t> bytes_;
};

// Paths of the form "/saf/<descriptor>/<display name>" stand for descriptors held by the bridge.
class DescriptorFileSystem : public midibn::platform::FileSystem {
public:
    std::unique_ptr<midibn::platform::ByteSource> open_read(const std::string& path, std::string& error) override {
        int fd = -1;
        if (path.compare(0, 5, "/saf/") != 0 || std::sscanf(path.c_str() + 5, "%d", &fd) != 1 || fd < 0) {
            error = "Could not open the file: it was not chosen through the file picker.";
            return nullptr;
        }
        const int copy = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
        if (copy < 0) {
            error = "Could not open the chosen file (system error " + std::to_string(errno) + ").";
            return nullptr;
        }
        struct stat info;
        if (::fstat(copy, &info) == 0 && S_ISREG(info.st_mode))
            return std::unique_ptr<midibn::platform::ByteSource>(new FdSource(copy, static_cast<int64_t>(info.st_size)));
        // Not a regular file (a document provider streaming from the cloud): read it all once.
        std::vector<uint8_t> bytes;
        uint8_t block[65536];
        for (;;) {
            const ssize_t n = ::read(copy, block, sizeof(block));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            bytes.insert(bytes.end(), block, block + n);
        }
        ::close(copy);
        if (bytes.empty()) {
            error = "The chosen file is empty or could not be read.";
            return nullptr;
        }
        return std::unique_ptr<midibn::platform::ByteSource>(new FdSource(std::move(bytes)));
    }
};

// ------------------------------------------------------------------------------------------------ output: the route catalog

// The Java side of the device list and of open/close (org.midibottleneck.core.PlayerBridge.OutputCatalog, implemented by
// the player's RouteCatalog). Sends never come here: RoutedOutput (routed_output.h) forwards them to the native
// BatchingOutput. Calls come from the controller's thread (the UI thread); open_device may block for seconds in Java.
class JavaCatalog : public midibn::android::RouteCatalog {
public:
    void restart_level_meter() override { midibn::android::fm_route_instance().meter_reset(); }   //
    void restart_statistics() override {   // both built-in synths, whichever is open
        midibn::android::fm_route_instance().reset_counters();
        midibn::android::fm_route_instance().meter_reset();
        midibn::android::sonivox_route_restart_worst_render();
    }
    JavaCatalog(JNIEnv* env, jobject catalog) {
        catalog_ = env->NewGlobalRef(catalog);
        jclass cls = env->GetObjectClass(catalog);
        route_count_ = env->GetMethodID(cls, "routeCount", "()I");
        list_ = env->GetMethodID(cls, "list", "(I)[Ljava/lang/String;");
        open_ = env->GetMethodID(cls, "open", "(IILjava/lang/String;)Ljava/lang/String;");
        close_ = env->GetMethodID(cls, "close", "(I)V");
        unplugged_ = env->GetMethodID(cls, "outputUnplugged", "()Z");
        env->DeleteLocalRef(cls);
        clear_exception(env);
    }
    ~JavaCatalog() override {
        if (JNIEnv* env = env_for_thread()) env->DeleteGlobalRef(catalog_);
    }

    size_t route_count() override {
        JNIEnv* env = env_for_thread();
        if (!env) return 0;
        jint n = env->CallIntMethod(catalog_, route_count_);
        if (clear_exception(env) || n < 0) return 0;
        return static_cast<size_t>(n);
    }

    std::vector<std::string> list_devices(size_t route) override {
        std::vector<std::string> result;
        JNIEnv* env = env_for_thread();
        if (!env) return result;
        jobjectArray names = static_cast<jobjectArray>(env->CallObjectMethod(catalog_, list_, static_cast<jint>(route)));
        if (clear_exception(env) || !names) return result;
        const jsize n = env->GetArrayLength(names);
        for (jsize i = 0; i < n; ++i) {
            jstring s = static_cast<jstring>(env->GetObjectArrayElement(names, i));
            result.push_back(from_java(env, s));
            if (s) env->DeleteLocalRef(s);
        }
        env->DeleteLocalRef(names);
        return result;
    }

    std::string open_device(size_t route, size_t index, const std::string& name) override {
        const char* generic = "The MIDI device could not be opened.";
        JNIEnv* env = env_for_thread();
        if (!env) return generic;
        jstring jname = to_java(env, name);
        jstring err = static_cast<jstring>(env->CallObjectMethod(catalog_, open_, static_cast<jint>(route), static_cast<jint>(index), jname));
        if (jname) env->DeleteLocalRef(jname);
        if (clear_exception(env)) return generic;
        if (!err) return std::string();
        std::string text = from_java(env, err);
        env->DeleteLocalRef(err);
        return text.empty() ? std::string(generic) : text;
    }

    void close_route(size_t route) override {
        if (JNIEnv* env = env_for_thread()) {
            env->CallVoidMethod(catalog_, close_, static_cast<jint>(route));
            clear_exception(env);
        }
    }

    bool output_unplugged() override {
        JNIEnv* env = env_for_thread();
        if (!env || !unplugged_) return false;
        const jboolean yes = env->CallBooleanMethod(catalog_, unplugged_);
        return !clear_exception(env) && yes == JNI_TRUE;
    }

private:
    jobject catalog_ = nullptr;
    jmethodID route_count_ = nullptr, list_ = nullptr, open_ = nullptr, close_ = nullptr, unplugged_ = nullptr;
};

// ------------------------------------------------------------------------------------------------ the player

// Shared between the player and the wake callback so a late wake from a worker thread never touches a dead object.
struct WakeLink {
    std::mutex mutex;
    jobject bridge = nullptr;      // global reference to the PlayerBridge; null once the player is gone
    jmethodID method = nullptr;    // PlayerBridge.onNativeWake()
    jmethodID analysis_method = nullptr;   // PlayerBridge.onAnalysisWake()
    jmethodID channels_method = nullptr;   // PlayerBridge.onChannelsWake()
};

// ------------------------------------------------------------------------------------------------ Track routing page

// The Track routing page (the Android twin of the desktop Track routing window). All decisions live in the shared
// app::RoutingDialogModel; this is only the hand-off of the planner's worker thread. One job runs at a time; a result
// for an older generation is ignored by the model, and the page polls (RoutingPoll) while a plan is pending.
struct RoutingMailbox {
    std::mutex mutex;
    bool has = false;
    uint64_t generation = 0;
    std::shared_ptr<const midibn::routing::CompiledTrackRoute> route;
    bool failed = false;
    std::string message;
};

using SongPointer = decltype(std::declval<midibn::app::PlayerController&>().song());

struct RoutingSession {
    SongPointer song;                                   // the planner reads this song's store; kept alive for the jobs
    std::unique_ptr<midibn::app::RoutingDialogModel> model;
    std::shared_ptr<RoutingMailbox> box = std::make_shared<RoutingMailbox>();
    bool running = false;
    uint64_t song_revision = 0;
    int64_t plan_serial = 0;                            // counts the plans (and failures) the model has taken over
};

void routing_plan_job(const std::shared_ptr<RoutingMailbox>& box, const midibn::routing::RoutingSong& song,
                      const midibn::routing::TrackRoutingSettings& settings, uint64_t generation) {
    std::shared_ptr<const midibn::routing::CompiledTrackRoute> route;
    bool failed = false;
    std::string message;
    try {
        route = midibn::routing::compile_route(song, settings);
    } catch (const midibn::models::ModelException& exception) {
        failed = true;
        message = exception.message;
    } catch (const std::bad_alloc&) {
        failed = true;
        message = "There is not enough memory to calculate the routing plan.";
    } catch (...) {
        failed = true;
        message = "The routing plan could not be calculated.";
    }
    std::lock_guard<std::mutex> lock(box->mutex);
    box->generation = generation;
    box->route = std::move(route);
    box->failed = failed;
    box->message = message;
    box->has = true;
}

void routing_start_job(midibn::app::PlayerController& controller, RoutingSession& s) {
    if (s.running || !s.model->plan_pending()) return;
    const uint64_t generation = s.model->generation();
    midibn::routing::RoutingSong song = s.model->song();
    midibn::routing::TrackRoutingSettings settings = s.model->settings();
    std::shared_ptr<RoutingMailbox> box = s.box;
    SongPointer keep = s.song;
    auto body = [box, keep, song, settings, generation]() { routing_plan_job(box, song, settings, generation); };
    midibn::platform::PlatformError error;
    std::unique_ptr<midibn::platform::Thread> thread;
    if (controller.services()) thread = controller.services()->start_thread(body, midibn::platform::ThreadPriority::Normal, "Track routing planner", error);
    s.running = true;
    if (thread) {
        thread->detach();   // the job owns what it uses; closing the page never waits for it
        return;
    }
    body();   // no worker thread available: calculate here
}

// A finished plan is handed to the model; true when the model took it over (rows and preview changed).
bool routing_take_result(midibn::app::PlayerController& controller, RoutingSession& s) {
    uint64_t generation = 0;
    std::shared_ptr<const midibn::routing::CompiledTrackRoute> route;
    bool failed = false, has = false;
    std::string message;
    {
        std::lock_guard<std::mutex> lock(s.box->mutex);
        has = s.box->has;
        if (has) {
            generation = s.box->generation;
            route = std::move(s.box->route);
            failed = s.box->failed;
            message = s.box->message;
            s.box->has = false;
        }
    }
    if (!has) return false;
    s.running = false;
    const bool changed = failed ? s.model->plan_failed(generation, message) : s.model->plan_ready(generation, route);
    if (changed) ++s.plan_serial;
    if (s.model->plan_pending()) routing_start_job(controller, s);   // the settings changed again while that job ran
    return changed;
}

// ------------------------------------------------------------------------------------------------ Analysis page

// The Analysis page (the Android twin of the desktop Analysis window). All decisions live in the shared
// app::AnalysisWindowModel (requests, cancellation, caches, the graph's view, the report and inspection texts). This is
// the hand-off: the model's worker thread wakes the page, the graph's two frames leave as a list of drawing steps (the
// same steps the GTK window draws), and the page measures text in its own font through GraphMeasurer.
//
// Drawing steps (ints; keep in step with GraphOps.java): OP_FILL x y w h color alpha / OP_STROKE_RECT x y w h color alpha /
// OP_LINE x0 y0 x1 y1 color alpha dash width10 / OP_POLY x0 color width10 count y... / OP_DIAMOND cx cy r color alpha /
// OP_TEXT x y w h color flags alpha textIndex (flags: align 0 left, 1 centre, 2 right; +4 shortens with "...").
enum GraphOp { OP_FILL, OP_STROKE_RECT, OP_LINE, OP_POLY, OP_DIAMOND, OP_TEXT };
// The colour roles of the graph (GraphColors.java gives each its value in light and dark).
enum GraphColor {
    GC_BACKGROUND, GC_FOREGROUND, GC_SILVER, GC_GRID, GC_EVENTS, GC_BYTES, GC_GATE, GC_CAPACITY, GC_OVERFLOW, GC_TICK, GC_CLUSTER,
    GC_PRESSURE_LOW, GC_PRESSURE_MEDIUM, GC_PRESSURE_HIGH, GC_PRESSURE_OVER, GC_PLAYBACK_MARKER, GC_OUTPUT_MARKER,
    GC_OVERLAY_BACKGROUND, GC_OVERLAY_OUTLINE, GC_OVERLAY_TEXT, GC_PIN, GC_HOVER, GC_TIP_BACKGROUND, GC_TIP_TEXT, GC_COUNT
};

struct AnalysisSession {
    std::unique_ptr<midibn::app::AnalysisWindowModel> model;
    jobject measurer = nullptr;       // global reference to PlayerBridge.TextMeasurer, or null
    jmethodID width_method = nullptr;
    float scale = 1.0f;               // device pixels per canonical (96 dpi) pixel
    int text_height = 14;

    int px(int canonical) const { return static_cast<int>(std::lround(canonical * scale)); }

    void release_measurer() {
        if (!measurer) return;
        if (JNIEnv* env = env_for_thread()) env->DeleteGlobalRef(measurer);
        measurer = nullptr;
    }

    void install_hooks() {
        AnalysisSession* self = this;
        midibn::app::WorkloadGraphModel& g = model->graph();
        g.set_text_measure([self](const std::string& text, bool) {
            midibn::app::GraphSize size;
            size.height = self->text_height;
            JNIEnv* env = self->measurer ? env_for_thread() : nullptr;
            if (!env) { size.width = static_cast<int>(text.size()) * 6; return size; }
            jstring js = to_java(env, text);
            jint w = env->CallIntMethod(self->measurer, self->width_method, js);
            if (js) env->DeleteLocalRef(js);
            if (clear_exception(env) || w < 0) w = static_cast<jint>(text.size()) * 6;
            size.width = w;
            return size;
        });
        g.set_scale([self](int canonical) { return self->px(canonical); });
    }

    ~AnalysisSession() {
        // The model must not call back into the page after it is gone.
        if (model) {
            model->graph().set_text_measure([](const std::string& text, bool) {
                midibn::app::GraphSize size;
                size.width = static_cast<int>(text.size()) * 6;
                size.height = 13;
                return size;
            });
        }
        model.reset();
        release_measurer();
    }
};

// Collects the drawing steps of one frame.
struct GraphOps {
    std::vector<jint> ops;
    std::vector<std::string> texts;
    void fill(int x, int y, int w, int h, int color, int alpha) {
        ops.insert(ops.end(), { OP_FILL, x, y, w, h, color, alpha });
    }
    void stroke_rect(int x, int y, int w, int h, int color, int alpha) {
        ops.insert(ops.end(), { OP_STROKE_RECT, x, y, w, h, color, alpha });
    }
    void line(int x0, int y0, int x1, int y1, int color, int alpha, int dash, int width10) {
        ops.insert(ops.end(), { OP_LINE, x0, y0, x1, y1, color, alpha, dash, width10 });
    }
    void poly(int x0, const std::vector<int>& ys, int color, int width10) {
        if (ys.size() < 2) return;
        ops.insert(ops.end(), { OP_POLY, x0, color, width10, static_cast<jint>(ys.size()) });
        ops.insert(ops.end(), ys.begin(), ys.end());
    }
    void diamond(int cx, int cy, int r, int color, int alpha) {
        ops.insert(ops.end(), { OP_DIAMOND, cx, cy, r, color, alpha });
    }
    void text(const std::string& s, const midibn::app::GraphRect& r, int color, int align, bool shorten, int alpha = 255) {
        if (s.empty() || r.width <= 0) return;
        ops.insert(ops.end(), { OP_TEXT, r.x, r.y, r.width, r.height, color, align | (shorten ? 4 : 0), alpha,
                                static_cast<jint>(texts.size()) });
        texts.push_back(s);
    }
};

// The static frame: the same steps as GTK's draw_static.
void analysis_static_ops(AnalysisSession& s, int width, int height, GraphOps& o) {
    using midibn::app::GraphRect;
    const midibn::app::GraphStaticFrame& f = s.model->graph().static_frame();
    o.fill(0, 0, width, height, GC_BACKGROUND, 255);
    if (f.empty) {
        GraphRect r;
        r.width = width;
        r.height = height;
        o.text(f.message, r, GC_SILVER, 1, true);
        return;
    }
    const GraphRect& a = f.area;
    o.text(f.scope.text, f.scope.bounds, GC_FOREGROUND, 0, false);
    o.stroke_rect(a.x, a.y, a.width, a.height, GC_GRID, 255);
    for (int gy : f.grid_y) o.line(a.x, gy, a.right(), gy, GC_GRID, 255, 0, 10);
    for (int ox : f.overflow_x) o.fill(ox, a.y, 1, a.height, GC_OVERFLOW, 65);
    const int p3 = s.px(3);
    const int plot_width = std::max(1, p3 / 2 + p3 % 2);   // 1.5 canonical pixels, rounded up
    o.poly(a.x, f.source_y, f.bytes_model ? GC_BYTES : GC_EVENTS, plot_width * 10);
    if (!f.gate_y.empty()) o.poly(a.x, f.gate_y, GC_GATE, plot_width * 10);
    if (f.capacity_y >= 0) o.line(a.x, f.capacity_y, a.right(), f.capacity_y, GC_CAPACITY, 220, 1, 10);
    o.text(f.title.text, f.title.bounds, GC_FOREGROUND, 0, true);
    o.text(f.scale.text, f.scale.bounds, GC_FOREGROUND, 2, false);
    for (const midibn::app::GraphAxisTick& t : f.ticks) {
        o.line(t.x, t.mark_top, t.x, t.mark_bottom, GC_TICK, 255, 0, 10);
        o.text(t.label, t.label_bounds, GC_SILVER, 1, false);
    }
    for (int x : f.cluster_x) o.diamond(x, f.cluster_y, f.cluster_radius, GC_CLUSTER, 225);
    static const int pressure_alpha[4] = { 100, 150, 190, 210 };
    for (const midibn::app::GraphPressureStrip& p : f.pressure) {
        const int level = static_cast<int>(p.level);
        o.fill(p.x, f.pressure_y, 1, f.pressure_height, GC_PRESSURE_LOW + level, pressure_alpha[level]);
    }
    for (const midibn::app::GraphTextItem& item : f.legend) o.text(item.text, item.bounds, GC_SILVER, 0, true);
}

// The dynamic frame: the same steps as GTK's draw_dynamic.
void analysis_dynamic_ops(AnalysisSession& s, GraphOps& o) {
    using midibn::app::GraphRect;
    midibn::app::GraphDynamicFrame f = s.model->graph().dynamic_frame();
    const GraphRect a = s.model->graph().graph_area();
    for (const midibn::app::GraphLiveMarker& m : f.markers) {
        if (m.midi_output) o.line(m.x, a.y, m.x, a.bottom(), GC_OUTPUT_MARKER, 225, 3, 10);
        else o.line(m.x, a.y, m.x, a.bottom(), GC_PLAYBACK_MARKER, 225, 2, 10);
    }
    if (f.overlay_visible) {
        const GraphRect& r = f.overlay_bounds;
        o.fill(r.x, r.y, r.width, r.height, GC_OVERLAY_BACKGROUND, 218);
        o.stroke_rect(r.x, r.y, r.width - 1, r.height - 1, GC_OVERLAY_OUTLINE, 130);
        for (const midibn::app::GraphTextItem& item : f.overlay_lines) o.text(item.text, item.bounds, GC_OVERLAY_TEXT, 0, true);
    }
    if (f.pin_visible) o.line(f.pin_x, a.y, f.pin_x, a.bottom(), GC_PIN, 255, 1, 10);
    if (f.hover_visible) o.line(f.hover_x, a.y, f.hover_x, a.bottom(), GC_HOVER, 230, 0, 10);
    if (f.tip_visible) {
        const GraphRect& t = f.tip_bounds;
        o.fill(t.x, t.y, t.width, t.height, GC_TIP_BACKGROUND, 220);
        GraphRect tx = t;
        tx.x += s.px(4);
        tx.width -= s.px(6);
        o.text(f.tip_text, tx, GC_TIP_TEXT, 0, false);
    }
}

// ------------------------------------------------------------------------------------------------ Channels page

// The Channels page (the Android twin of the desktop Channels window). All decisions live in the shared
// app::ChannelSession (follows the player, requests, the editor's state machine, feedback) and app::ChannelGridModel (the
// cells' text, colour, font and tooltip, the column headings and tooltips). This is only the hand-off: the grid leaves as
// the text of the cells that changed plus a style number for every cell; the editor's gestures arrive as calls.
struct ChannelsSession {
    std::unique_ptr<midibn::app::PlaybackEngineChannels> access;
    std::unique_ptr<midibn::app::ChannelSession> session;
    std::array<uint16_t, 16> dirty{};                      // cells changed since the page last took them
    std::vector<midibn::app::ChannelFeedback> feedback;    // tips and status not yet taken by the page
    int scrub_x = 0;                                       // where the shared editor believes the (virtual) pointer is
};

struct Player {
    std::shared_ptr<WakeLink> link;
    std::shared_ptr<midibn::platform::FileSystem> files;   // shared with a loader that outlives the player
    std::unique_ptr<midibn::app::PlayerController> controller;
    std::unique_ptr<AnalysisSession> analysis;   // the open Analysis page, or null
    std::unique_ptr<RoutingSession> routing;   // the open Track routing page, or null
    std::unique_ptr<ChannelsSession> channels;   // the open Channels page, or null
    std::vector<int> fds;          // descriptors handed in by the file picker; the last one is the current file
    std::vector<std::string> last_texts;   // the snapshot texts last handed to Java (a text is converted and set only when it changed)
    std::vector<char> last_known;
    std::string rate_items_text;
};

Player* player_of(jlong handle) { return reinterpret_cast<Player*>(handle); }

void close_retired_descriptors(Player* p, bool all) {
    if (p->fds.empty()) return;
    const size_t keep = all ? 0 : 1;
    if (!all && p->controller && p->controller->loading()) return;
    while (p->fds.size() > keep) {
        ::close(p->fds.front());
        p->fds.erase(p->fds.begin());
    }
}

// Indices into the snapshot arrays; they mirror the constants in PlayerBridge.java (keep in step).
enum Num {
    N_LOADING, N_LOAD_OVERALL, N_LOAD_STAGE, N_OUTPUT_SELECTED, N_OUTPUT_ENABLED,
    N_QUEUE_CHECKED, N_QUEUE_ENABLED, N_QUEUE_VALUE, N_QUEUE_MIN, N_QUEUE_MAX, N_QUEUE_VALUE_ENABLED,
    N_OVERFLOW_SELECTED, N_OVERFLOW_ENABLED, N_RATE_CHOICE, N_RATE_FORWARD,
    N_PROC_VALUE, N_PROC_MIN, N_PROC_MAX, N_PROC_ENABLED, N_PROC_VISIBLE, N_UNIT_VISIBLE,
    N_DIN_VISIBLE, N_DIN_ENABLED, N_SLIDER_VALUE, N_SLIDER_ENABLED,
    N_PLAY_ENABLED, N_STOP_ENABLED, N_SEEK_ENABLED, N_POSITION_US, N_DURATION_US,
    N_QUEUE_LIMITED, N_VIRTUAL_QUEUE, N_AGE_PRESSURE, N_OCCUPIED, N_LIMIT, N_OVERFLOW_PULSE,
    N_NEEDS_REFRESH, N_HAS_SONG, N_STATE, N_ROUTING_AVAILABLE,
    N_APPLY_QUEUE_CHECKED, N_APPLY_QUEUE_ENABLED, N_QUEUE_AGE_CHECKED, N_QUEUE_AGE_ENABLED,
    N_CHASE_CHECKED, N_CHASE_ENABLED, N_PRESERVE_CHECKED, N_PRESERVE_ENABLED,
    N_PACED_CHECKED, N_PACED_ENABLED, N_SCALE_CHECKED, N_SCALE_ENABLED, N_CURRENT_LAG_US, N_TEMPO_VALUE,
    N_QUEUE_COMMON, N_QUEUE_COMMON_DEFAULT, N_PROC_COMMON, N_PROC_COMMON_DEFAULT, N_PROC_DECIMALS,
    N_PACED_ALLOWANCE_US,
    N_LISTED_SONGS,   // how many songs the list offers (0: no list)
    N_STAT_RESTARTS,   // how many times the player's statistics have started again
    N_COUNT
};
enum Text {
    T_OPEN, T_FILE, T_FILE_INFO, T_LOAD_STATUS, T_STATE, T_OUTPUT_ITEMS, T_OVERFLOW_ITEMS,
    T_QUEUE_CHECK, T_EVENTS_LABEL, T_OVERFLOW_LABEL, T_RATE_LABEL, T_SERVICE_LABEL, T_SERVICE_UNIT,
    T_PLAY,
    // The statistics cells as the desktop Analysis window's Playback statistics list them, then the maximum rate.
    T_STAT_PLAYBACK, T_STAT_TIMELINE, T_STAT_QUEUE, T_STAT_EVENTS, T_STAT_OUTPUT_RATE, T_STAT_SPEED, T_STAT_LAG, T_STAT_MAX_RATE,
    T_PRESSURE, T_PRESSURE_TIP, T_RATE_ITEMS, T_RATE_TIP, T_QUEUE_TIP, T_OVERFLOW_TIP, T_SLIDER_TIP, T_PLAY_TIP,
    T_FILE_TIP, T_NO_SONG, T_TEMPO_READOUT, T_TEMPO_TIP,
    T_COUNT
};

std::string join_lines(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += '\n';
        out += items[i];
    }
    return out;
}

// ---- MIDI In (DD-234): the Java InputCatalog lists and opens android.media.midi devices; a device's bytes come
// back through PlayerBridge.nativeInputData(token, ...) on a Java thread, are cut into messages by MidiByteParser and handed
// to the live session's sink. close() stops the Java side first and then unregisters the token under the same mutex the
// delivery holds, so no callback runs after close() returns.

struct InputTarget {
    InputTarget(midibn::platform::MidiInputSink* s, int source) : parser(s, source), sink(s), source(source) {}
    midibn::android::MidiByteParser parser;
    midibn::platform::MidiInputSink* sink;
    int source;
};
std::mutex g_input_mutex;
std::map<jlong, std::unique_ptr<InputTarget>> g_input_targets;
jlong g_next_input_token = 1;

class JavaInputCatalog {
public:
    JavaInputCatalog(JNIEnv* env, jobject catalog) {
        catalog_ = env->NewGlobalRef(catalog);
        jclass cls = env->GetObjectClass(catalog);
        list_ = env->GetMethodID(cls, "list", "()[Ljava/lang/String;");
        open_ = env->GetMethodID(cls, "open", "(ILjava/lang/String;J)Ljava/lang/String;");
        close_ = env->GetMethodID(cls, "close", "(J)V");
        env->DeleteLocalRef(cls);
        clear_exception(env);
    }
    ~JavaInputCatalog() {
        if (JNIEnv* env = env_for_thread()) env->DeleteGlobalRef(catalog_);
    }
    std::vector<midibn::platform::InputDeviceInfo> list() {
        std::vector<midibn::platform::InputDeviceInfo> result;
        JNIEnv* env = env_for_thread();
        if (!env) return result;
        jobjectArray names = static_cast<jobjectArray>(env->CallObjectMethod(catalog_, list_));
        if (clear_exception(env) || !names) return result;
        const jsize n = env->GetArrayLength(names);
        for (jsize i = 0; i < n; ++i) {
            jstring s = static_cast<jstring>(env->GetObjectArrayElement(names, i));
            midibn::platform::InputDeviceInfo info;
            info.device_id = static_cast<uint32_t>(i);
            info.name = from_java(env, s);
            result.push_back(info);
            if (s) env->DeleteLocalRef(s);
        }
        env->DeleteLocalRef(names);
        return result;
    }
    std::string open(uint32_t index, const std::string& name, jlong token) {
        const char* generic = "The MIDI input could not be opened.";
        JNIEnv* env = env_for_thread();
        if (!env) return generic;
        jstring jname = to_java(env, name);
        jstring err = static_cast<jstring>(env->CallObjectMethod(catalog_, open_, static_cast<jint>(index), jname, token));
        if (jname) env->DeleteLocalRef(jname);
        if (clear_exception(env)) return generic;
        if (!err) return std::string();
        std::string text = from_java(env, err);
        env->DeleteLocalRef(err);
        return text.empty() ? std::string(generic) : text;
    }
    void close(jlong token) {
        if (JNIEnv* env = env_for_thread()) {
            env->CallVoidMethod(catalog_, close_, token);
            clear_exception(env);
        }
    }
private:
    jobject catalog_ = nullptr;
    jmethodID list_ = nullptr, open_ = nullptr, close_ = nullptr;
};

class JavaMidiInput : public midibn::platform::MidiInput {
public:
    explicit JavaMidiInput(std::shared_ptr<JavaInputCatalog> catalog) : catalog_(std::move(catalog)) {}
    ~JavaMidiInput() override { close(); }
    const char* backend_name() const override { return "Android MIDI"; }
    std::vector<midibn::platform::InputDeviceInfo> enumerate() const override { return catalog_->list(); }
    midibn::platform::OutputStatus open(uint32_t device_id, midibn::platform::MidiInputSink* sink, int source) override {
        close();
        std::string name;
        for (const midibn::platform::InputDeviceInfo& info : catalog_->list()) if (info.device_id == device_id) name = info.name;
        jlong token;
        {
            std::lock_guard<std::mutex> lock(g_input_mutex);
            token = g_next_input_token++;
            g_input_targets[token].reset(new InputTarget(sink, source));
        }
        const std::string error = catalog_->open(device_id, name, token);
        if (!error.empty()) {
            std::lock_guard<std::mutex> lock(g_input_mutex);
            g_input_targets.erase(token);
            return midibn::platform::OutputStatus::failure(midibn::platform::OutputErrorKind::IoError, error);
        }
        token_ = token;
        return midibn::platform::OutputStatus::success();
    }
    midibn::platform::OutputStatus close() override {
        if (token_ == 0) return midibn::platform::OutputStatus::success();
        catalog_->close(token_);   // the Java side stops delivering ...
        {
            std::lock_guard<std::mutex> lock(g_input_mutex);   // ... and a delivery in progress has finished
            g_input_targets.erase(token_);
        }
        token_ = 0;
        return midibn::platform::OutputStatus::success();
    }
    bool is_open() const override { return token_ != 0; }
private:
    std::shared_ptr<JavaInputCatalog> catalog_;
    jlong token_ = 0;
};

// The Track routing page's plain words: a String[] of UTF-16 texts, and a number as text.
jobjectArray to_java_array16(JNIEnv* env, const std::vector<std::u16string>& items) {
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(items.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < items.size(); ++i) {
        jstring js = to_java16(env, items[i]);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    return array;
}

std::u16string digits16(long long value) {
    const std::string s = std::to_string(value);
    return std::u16string(s.begin(), s.end());
}

} // namespace

extern "C" {

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeInputData(JNIEnv* env, jclass, jlong token, jbyteArray data, jint offset, jint count) {
    if (!data || offset < 0 || count <= 0) return;
    std::vector<uint8_t> bytes(static_cast<size_t>(count));
    env->GetByteArrayRegion(data, offset, count, reinterpret_cast<jbyte*>(bytes.data()));
    if (env->ExceptionCheck()) { env->ExceptionClear(); return; }
    midibn::android::sonivox_probe_input(bytes.data(), bytes.size());   // the MIDI In latency probe starts here
    std::lock_guard<std::mutex> lock(g_input_mutex);
    std::map<jlong, std::unique_ptr<InputTarget>>::iterator it = g_input_targets.find(token);
    if (it != g_input_targets.end()) it->second->parser.feed(bytes.data(), bytes.size());
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeInputLost(JNIEnv* env, jclass, jlong token, jstring message) {
    const std::string text = from_java(env, message);
    std::lock_guard<std::mutex> lock(g_input_mutex);
    std::map<jlong, std::unique_ptr<InputTarget>>::iterator it = g_input_targets.find(token);
    if (it != g_input_targets.end()) it->second->sink->on_input_lost(it->second->source, text);
}

// ---- creation and destruction

JNIEXPORT jlong JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeCreate(JNIEnv* env, jobject self, jobject catalog, jobject inputs) {
    if (!g_vm) env->GetJavaVM(&g_vm);
    // the built-in synth lets live MIDI In through at the next audio block (not the file playback's fixed delay).
    midibn::android::set_sonivox_live_send_query(&midibn::app::live_send_active);
    midibn::android::set_route_live_send_query(&midibn::app::live_send_active);   // live MIDI In goes to the companion's Port 2
    std::unique_ptr<Player> player(new Player());
    player->link = std::make_shared<WakeLink>();
    player->link->bridge = env->NewGlobalRef(self);
    jclass cls = env->GetObjectClass(self);
    player->link->method = env->GetMethodID(cls, "onNativeWake", "()V");
    player->link->analysis_method = env->GetMethodID(cls, "onAnalysisWake", "()V");
    player->link->channels_method = env->GetMethodID(cls, "onChannelsWake", "()V");
    env->DeleteLocalRef(cls);

    player->files.reset(new DescriptorFileSystem());
    midibn::app::PlayerEnvironment pe;
    pe.services = std::make_shared<midibn::posix::PosixEngineServices>();
    pe.files = player->files.get();
    pe.files_owner = player->files;
    if (catalog) {
        // One output object serves the device list and the output slot (the controller keeps it). It lists and opens
        // through the Java catalog; every send goes straight into the native route output (routed_output.h).
        std::shared_ptr<midibn::android::RouteCatalog> routes(new JavaCatalog(env, catalog));
        std::shared_ptr<midibn::platform::MidiOutput> output(new midibn::android::RoutedOutput(routes));
        pe.list_devices = [output] { return output->enumerate(); };
        pe.create_winmm = [output] { return output; };
        pe.output_unplugged = [routes] { return routes->output_unplugged(); };   // playback stopped on a failure: was the device unplugged?
    } else {
        pe.list_devices = [] { return std::vector<midibn::platform::OutputDeviceInfo>(); };
    }
    if (inputs) {   // MIDI In (default off): the Java InputCatalog lists android.media.midi devices; their bytes come back through nativeInputData
        std::shared_ptr<JavaInputCatalog> in(new JavaInputCatalog(env, inputs));
        pe.list_inputs = [in] { return in->list(); };
        pe.create_input = [in] { return std::unique_ptr<midibn::platform::MidiInput>(new JavaMidiInput(in)); };
    }
    pe.defer_device_listing = false;
    pe.quiet_output_removal = true;  // an unplugged output becomes None; the app shows a short line, not a dialog
    pe.pointer_size = static_cast<int>(sizeof(void*));
    pe.private_bytes = [] { return static_cast<int64_t>(midibn::posix::process_memory().current_private); };
    std::shared_ptr<WakeLink> link = player->link;
    pe.wake_ui = [link] {
        std::lock_guard<std::mutex> lock(link->mutex);
        if (!link->bridge) return;
        JNIEnv* e = env_for_thread();
        if (!e) return;
        e->CallVoidMethod(link->bridge, link->method);
        clear_exception(e);
    };
    player->controller.reset(new midibn::app::PlayerController(pe));
    player->controller->set_compact(true);   // the phone layout uses the short statistics and file-information forms
    return reinterpret_cast<jlong>(player.release());
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeDestroy(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (!p) return;
    {   // no wake call can reach Java after this
        std::lock_guard<std::mutex> lock(p->link->mutex);
        if (p->link->bridge) env->DeleteGlobalRef(p->link->bridge);
        p->link->bridge = nullptr;
    }
    p->analysis.reset();
    p->routing.reset();
    p->channels.reset();
    p->controller.reset();   // stops the engine
    close_retired_descriptors(p, true);
    delete p;
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeShutdown(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    return p->controller->shutdown() ? JNI_TRUE : JNI_FALSE;
}

// ---- events

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePump(JNIEnv*, jobject, jlong handle) {
    player_of(handle)->controller->pump();
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeOpenFile(JNIEnv* env, jobject, jlong handle, jint fd, jstring name) {
    Player* p = player_of(handle);
    std::string display = from_java(env, name);
    std::replace(display.begin(), display.end(), '/', '_');
    std::replace(display.begin(), display.end(), '\\', '_');
    if (display.empty()) display = "MIDI file";
    p->fds.push_back(static_cast<int>(fd));
    p->controller->open_file("/saf/" + std::to_string(static_cast<int>(fd)) + "/" + display);
}

// ---- the songs of a ZIP file with several MIDI files, or of a MIDI file with several songs (the core's list)

// Null while there is no list, else the title followed by one name per song.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeListedSongs(JNIEnv* env, jobject, jlong handle) {
    const auto& c = *player_of(handle)->controller;
    const auto& songs = c.listed_songs();
    if (songs.empty()) return nullptr;
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(songs.size() + 1), env->FindClass("java/lang/String"), nullptr);
    if (!array) return nullptr;
    for (size_t i = 0; i <= songs.size(); ++i) {
        jstring js = to_java(env, i == 0 ? c.listed_songs_title() : songs[i - 1].label);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);   // a ZIP file can hold thousands
    }
    return array;
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeListedSongsTitle(JNIEnv* env, jobject, jlong handle) {
    return to_java(env, player_of(handle)->controller->listed_songs_title());
}

JNIEXPORT jint JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeListedSongIndex(JNIEnv*, jobject, jlong handle) {
    return player_of(handle)->controller->listed_song_index();
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeOpenListedSong(JNIEnv*, jobject, jlong handle, jint index) {
    player_of(handle)->controller->open_listed_song(static_cast<int>(index));
}

// True when the loaded file is not a plain file but a stream (an online provider): it could be read only once.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeSongFileIsStream(JNIEnv*, jobject, jlong handle) {
    const Player* p = player_of(handle);
    struct stat info;
    return !p->fds.empty() && ::fstat(p->fds.back(), &info) == 0 && !S_ISREG(info.st_mode) ? JNI_TRUE : JNI_FALSE;
}

// Puts a newly opened descriptor of the same file in the place of the loaded one's (a loader still running reads its own copy).
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRenewSongFile(JNIEnv*, jobject, jlong handle, jint fd) {
    Player* p = player_of(handle);
    if (!p->fds.empty()) ::dup3(static_cast<int>(fd), p->fds.back(), O_CLOEXEC);
    ::close(static_cast<int>(fd));
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeCancelLoad(JNIEnv*, jobject, jlong handle) {
    player_of(handle)->controller->cancel_load();
}

// Returns {title, heading, text} when a large-file decision is waiting, else null.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLargeFileDecision(JNIEnv* env, jobject, jlong handle) {
    std::string title, heading, text;
    if (!player_of(handle)->controller->large_file_decision_pending(title, heading, text)) return nullptr;
    jobjectArray array = env->NewObjectArray(3, env->FindClass("java/lang/String"), nullptr);
    env->SetObjectArrayElement(array, 0, to_java(env, title));
    env->SetObjectArrayElement(array, 1, to_java(env, heading));
    env->SetObjectArrayElement(array, 2, to_java(env, text));
    return array;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnswerLargeFile(JNIEnv*, jobject, jlong handle, jboolean accepted) {
    player_of(handle)->controller->answer_large_file(accepted == JNI_TRUE);
}

// Returns the queued messages as {kind, title, text} triples (kind "0" information, "1" warning, "2" error).
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeTakeMessages(JNIEnv* env, jobject, jlong handle) {
    std::vector<midibn::app::UiMessage> messages = player_of(handle)->controller->take_messages();
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(messages.size() * 3), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < messages.size(); ++i) {
        env->SetObjectArrayElement(array, static_cast<jsize>(i * 3), to_java(env, std::to_string(static_cast<int>(messages[i].kind))));
        env->SetObjectArrayElement(array, static_cast<jsize>(i * 3 + 1), to_java(env, messages[i].title));
        env->SetObjectArrayElement(array, static_cast<jsize>(i * 3 + 2), to_java(env, messages[i].text));
    }
    return array;
}

// ---- MIDI In (the choice lives in the controller; these are thin calls)

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveAvailable(JNIEnv*, jobject, jlong handle) {
    return player_of(handle)->controller->live_input_available() ? JNI_TRUE : JNI_FALSE;
}

// One entry per input device: "1" or "0" (ticked) followed by the name.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveItems(JNIEnv* env, jobject, jlong handle) {
    midibn::app::PlayerController& c = *player_of(handle)->controller;
    c.refresh_live_inputs();
    const std::vector<std::string>& items = c.live_input_items();
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(items.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < items.size(); ++i)
        env->SetObjectArrayElement(array, static_cast<jsize>(i), to_java(env, std::string(c.live_input_device_ticked(i) ? "1" : "0") + items[i]));
    return array;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveToggle(JNIEnv*, jobject, jlong handle, jint index) {
    player_of(handle)->controller->toggle_live_input_device(static_cast<size_t>(index));
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveOn(JNIEnv*, jobject, jlong handle) {
    return player_of(handle)->controller->live_input_on() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveSetOn(JNIEnv*, jobject, jlong handle, jboolean on) {
    player_of(handle)->controller->set_live_input_on(on == JNI_TRUE);
}

// "Live notes skip the song's queue". Off = MIDI In shares the song's engine (LiveInputSession, as on the
// desktop). The built-in synth's own flag is set separately (SynthMidiRoute.nativeSetLiveSkipsQueue).
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeSetLiveSkipsQueue(JNIEnv*, jobject, jlong handle, jboolean skip) {
    player_of(handle)->controller->set_live_skips_queue(skip != JNI_FALSE);
}

// The same-device question (null when there is no risk).
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveFeedback(JNIEnv* env, jobject, jlong handle) {
    std::string question;
    return player_of(handle)->controller->live_input_feedback_risk(question) ? to_java(env, question) : nullptr;
}

JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeLiveText(JNIEnv* env, jobject, jlong handle) {
    const midibn::app::PlayerView& v = player_of(handle)->controller->view();
    jobjectArray array = env->NewObjectArray(2, env->FindClass("java/lang/String"), nullptr);
    env->SetObjectArrayElement(array, 0, to_java(env, v.live_input_text));
    env->SetObjectArrayElement(array, 1, to_java(env, v.live_input_tooltip));
    return array;
}

// ---- the selected output reports it is ready (the BASSMIDI companion has loaded its soundfont)

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeOutputReady(JNIEnv*, jobject, jlong handle) {
    player_of(handle)->controller->output_became_ready();
}

// ---- actions

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAction(JNIEnv*, jobject, jlong handle, jint action, jlong argument) {
    midibn::app::PlayerController& c = *player_of(handle)->controller;
    switch (action) {
    case 0: c.play_clicked(); break;
    case 1: c.stop_clicked(); break;
    case 2: c.seek_by(argument); break;                 // microseconds, signed
    case 3: c.seek_to(argument); break;                 // microseconds
    case 4: c.set_timeline_dragging(argument != 0); break;
    case 5: c.select_output(static_cast<int>(argument)); break;
    case 6: c.select_rate_choice(static_cast<midibn::app::RateModelChoice>(argument)); break;
    case 7: c.set_queue_limit_checked(argument != 0); break;
    case 8: c.set_queue_value(argument); break;
    case 9: c.set_overflow_selection(static_cast<int>(argument)); break;
    case 10: c.set_processing_value(argument); break;
    case 11: c.set_slider(static_cast<int>(argument)); break;
    case 12: c.din_preset(); break;
    case 13: c.reset_statistics_clicked(); break;
    case 14: c.toggle_apply_queue_limit_without_slowdown(); break;
    case 15: c.toggle_queue_age_limit(); break;
    case 16: c.toggle_state_chase(); break;
    case 17: c.toggle_preserve_pause_seek(); break;
    case 18: c.toggle_output_paced_timeline(); break;
    case 19: c.toggle_scale_note_interval_by_traffic(); break;
    case 20: c.refresh_devices(); break;
    case 21: c.set_tempo_percent(static_cast<int>(argument)); break;   // tempo scale in percent (10..400)
    case 22: c.set_output_paced_allowance_us(argument); break;   // microseconds, 0 = None, 0..1,000,000 (the controller clamps)
    case 23: c.drag_queue_value(argument); break;   // a drag step of the queue number
    case 24: c.end_queue_value_drag(); break;       // the drag's end (one restart, if the value needs one)
    default: break;
    }
}

// ---- the snapshot: one call per refresh fills a long[] and a String[] (indices: PlayerBridge.N_* and T_*).

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeSnapshot(JNIEnv* env, jobject, jlong handle, jlongArray numbers, jobjectArray texts) {
    Player* p = player_of(handle);
    midibn::app::PlayerController& c = *p->controller;
    c.refresh();
    close_retired_descriptors(p, false);
    const midibn::app::PlayerView& v = c.view();
    jlong n[N_COUNT] = {};
    n[N_LOADING] = v.loading;
    n[N_LOAD_OVERALL] = v.load_overall_permille;
    n[N_LOAD_STAGE] = v.load_stage_permille;
    n[N_OUTPUT_SELECTED] = v.output_selected;
    n[N_OUTPUT_ENABLED] = v.output_enabled;
    n[N_QUEUE_CHECKED] = v.queue_check_checked;
    n[N_QUEUE_ENABLED] = v.queue_check_enabled;
    n[N_QUEUE_VALUE] = v.queue_value.value;
    n[N_QUEUE_MIN] = v.queue_value.minimum;
    n[N_QUEUE_MAX] = v.queue_value.maximum;
    n[N_QUEUE_VALUE_ENABLED] = v.queue_value.enabled;
    n[N_OVERFLOW_SELECTED] = v.overflow_selected;
    n[N_OVERFLOW_ENABLED] = v.overflow_enabled;
    n[N_RATE_CHOICE] = static_cast<int>(v.rate_choice);
    n[N_RATE_FORWARD] = v.rate_forward_heading;
    n[N_PROC_VALUE] = v.processing_value.value;
    n[N_PROC_MIN] = v.processing_value.minimum;
    n[N_PROC_MAX] = v.processing_value.maximum;
    n[N_PROC_ENABLED] = v.processing_value.enabled;
    n[N_PROC_VISIBLE] = v.processing_value.visible;
    n[N_UNIT_VISIBLE] = v.service_unit_visible;
    n[N_DIN_VISIBLE] = v.din_visible;
    n[N_DIN_ENABLED] = v.din_enabled;
    n[N_SLIDER_VALUE] = v.slider_value;
    n[N_SLIDER_ENABLED] = v.slider_enabled;
    n[N_PLAY_ENABLED] = v.play_enabled;
    n[N_STOP_ENABLED] = v.stop_enabled;
    n[N_SEEK_ENABLED] = v.seek_enabled;
    n[N_POSITION_US] = v.position_us;
    n[N_DURATION_US] = v.duration_us;
    n[N_QUEUE_LIMITED] = v.statistics.queue_limited;
    n[N_VIRTUAL_QUEUE] = v.statistics.virtual_queue;
    n[N_AGE_PRESSURE] = v.statistics.age_pressure;
    n[N_OCCUPIED] = v.statistics.occupied;
    n[N_LIMIT] = v.statistics.limit;
    n[N_OVERFLOW_PULSE] = v.statistics.overflow_pulse;
    n[N_NEEDS_REFRESH] = c.needs_periodic_refresh();
    n[N_HAS_SONG] = c.has_song();
    n[N_STATE] = 0;   // set below from the state text
    n[N_ROUTING_AVAILABLE] = c.track_routing_available();
    n[N_TEMPO_VALUE] = v.tempo_value.value;
    n[N_QUEUE_COMMON] = v.queue_value.common_box;   // which list of common values the boxes offer (midibn::app::CommonBox; -1 none)
    n[N_QUEUE_COMMON_DEFAULT] = v.queue_value.common_default;
    n[N_PROC_COMMON] = v.processing_value.common_box;
    n[N_PROC_COMMON_DEFAULT] = v.processing_value.common_default;
    n[N_PROC_DECIMALS] = v.processing_value.decimals;
    n[N_APPLY_QUEUE_CHECKED] = v.menu.apply_queue_limit_checked;
    n[N_APPLY_QUEUE_ENABLED] = v.menu.apply_queue_limit_enabled;
    n[N_QUEUE_AGE_CHECKED] = v.menu.queue_age_checked;
    n[N_QUEUE_AGE_ENABLED] = v.menu.queue_age_enabled;
    n[N_CHASE_CHECKED] = v.menu.chase_checked;
    n[N_CHASE_ENABLED] = v.menu.chase_enabled;
    n[N_PRESERVE_CHECKED] = v.menu.preserve_checked;
    n[N_PRESERVE_ENABLED] = v.menu.preserve_enabled;
    n[N_PACED_CHECKED] = v.menu.output_paced_checked;
    n[N_PACED_ENABLED] = v.menu.output_paced_enabled;
    n[N_PACED_ALLOWANCE_US] = c.output_paced_allowance_us();
    n[N_LISTED_SONGS] = static_cast<jlong>(c.listed_songs().size());
    n[N_STAT_RESTARTS] = midibn::android::statistics_restarts().load();
    n[N_SCALE_CHECKED] = v.menu.scale_interval_checked;
    n[N_SCALE_ENABLED] = v.menu.scale_interval_enabled;
    // Engine state as a number for the service: 1 playing, 2 paused, 0 otherwise (the play button shows "Pause" while playing).
    const midibn::engine::PlaybackState engine_state = c.engine().state();
    n[N_STATE] = engine_state == midibn::engine::PlaybackState::Playing ? 1
        : engine_state == midibn::engine::PlaybackState::Paused ? 2 : 0;
    // One engine snapshot for the Analysis-window statistics below (the same quantities and wording as the desktop
    // Analysis window's Playback statistics, analysis_window_model.cpp update_playback_state) and the lag.
    const midibn::engine::PlaybackSnapshot live = c.engine().snapshot();
    n[N_CURRENT_LAG_US] = live.current_lag_microseconds;
    env->SetLongArrayRegion(numbers, 0, N_COUNT, n);

    std::string t[T_COUNT];
    t[T_OPEN] = v.open_button_text;
    t[T_FILE] = v.file_text;
    std::string info = v.file_info;
    info.erase(std::remove(info.begin(), info.end(), '\r'), info.end());
    t[T_FILE_INFO] = info;
    t[T_LOAD_STATUS] = v.load_status;
    t[T_STATE] = v.state_text;
    t[T_OUTPUT_ITEMS] = join_lines(v.output_items);
    t[T_OVERFLOW_ITEMS] = join_lines(v.overflow_items);
    t[T_QUEUE_CHECK] = v.queue_check_text;
    t[T_EVENTS_LABEL] = v.events_label;
    t[T_OVERFLOW_LABEL] = v.overflow_label;
    t[T_RATE_LABEL] = v.rate_label;
    t[T_SERVICE_LABEL] = v.service_value_label;
    t[T_SERVICE_UNIT] = v.service_unit;
    t[T_PLAY] = v.play_text;
    t[T_STAT_PLAYBACK] = midibn::engine::playback_state_name(live.state);
    t[T_STAT_TIMELINE] = midibn::format::format_timeline_output(live.intended_timeline_microseconds,
        live.last_dispatched_timeline_microseconds, false);
    t[T_STAT_QUEUE] = midibn::format::format_analysis_queue(live, c.culture());
    t[T_STAT_EVENTS] = midibn::format::format_event_counts(live, false, c.culture());
    t[T_STAT_OUTPUT_RATE] = c.output_rate_text();
    t[T_STAT_SPEED] = c.effective_speed_text();
    t[T_STAT_LAG] = midibn::format::format_analysis_lag(live, c.culture());
    t[T_STAT_MAX_RATE] = v.statistics.values[2];   // the main window's maximum-rate cell (the compact form); the Analysis list has none
    if (v.statistics.queue_limited) {
        t[T_PRESSURE] = midibn::format::format_queue_pressure_text(v.statistics.virtual_queue, v.statistics.age_pressure,
            v.statistics.occupied, v.statistics.limit, true, c.culture());
        t[T_PRESSURE_TIP] = midibn::format::queue_pressure_tooltip(v.statistics.virtual_queue, v.statistics.age_pressure,
            v.statistics.occupied, v.statistics.limit, c.culture());
    }
    if (p->rate_items_text.empty()) {   // the list of rate choices never changes: built once
        std::vector<std::string> rate_items;
        for (int i = 0; i < midibn::app::kRateModelChoiceCount; ++i)
            rate_items.push_back(midibn::app::rate_choice_full_label(static_cast<midibn::app::RateModelChoice>(i)));
        p->rate_items_text = join_lines(rate_items);
    }
    t[T_RATE_ITEMS] = p->rate_items_text;
    t[T_RATE_TIP] = v.rate_tooltip;
    t[T_QUEUE_TIP] = v.queue_check_tooltip;
    t[T_OVERFLOW_TIP] = v.overflow_tooltip;
    t[T_SLIDER_TIP] = v.slider_tooltip;
    t[T_PLAY_TIP] = v.play_tooltip;
    t[T_FILE_TIP] = v.file_tooltip;
    t[T_NO_SONG] = c.has_song() ? std::string() : c.no_song_message();
    t[T_TEMPO_READOUT] = v.tempo_readout;
    t[T_TEMPO_TIP] = v.tempo_value.tooltip;
    if (p->last_texts.size() != static_cast<size_t>(T_COUNT)) { p->last_texts.assign(T_COUNT, std::string()); p->last_known.assign(T_COUNT, 0); }
    for (int i = 0; i < T_COUNT; ++i) {
        if (p->last_known[i] && p->last_texts[i] == t[i]) continue;   // unchanged: Java still holds this text
        jstring s = to_java(env, t[i]);
        env->SetObjectArrayElement(texts, i, s);
        env->DeleteLocalRef(s);
        p->last_texts[i] = t[i];
        p->last_known[i] = 1;
    }
}

// ---- Track routing page (PlayerBridge.routing*; the model is app::RoutingDialogModel, as on Windows and Linux)

enum RoutingNum {
    R_TIER, R_CAPACITY, R_PERCUSSION, R_USABLE_MASK, R_USED_MASK, R_SELECTED, R_DEST_ENABLED, R_DEST_INDEX,
    R_APPLY_ENABLED, R_LOSSY_VISIBLE, R_LOSSY_CHECKED, R_ORIGINAL_ENABLED, R_STATUS_ERROR, R_PENDING, R_ROW_COUNT,
    R_PLAN_SERIAL, R_STALE, R_COUNT
};

// Opens the page's session (replacing an older one) for the loaded song; false when routing is not available now.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingOpen(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    midibn::app::PlayerController& c = *p->controller;
    p->routing.reset();
    SongPointer song = c.song();
    if (!song || !c.track_routing_available()) return JNI_FALSE;
    std::unique_ptr<RoutingSession> s(new RoutingSession());
    s->song = song;
    s->song_revision = c.song_revision();
    s->model.reset(new midibn::app::RoutingDialogModel(c.routing_song(), c.track_routing_settings(), c.track_route() != nullptr, c.culture()));
    routing_start_job(c, *s);
    p->routing = std::move(s);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingActive(JNIEnv*, jobject, jlong handle) {
    return player_of(handle)->routing ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingClose(JNIEnv*, jobject, jlong handle) {
    player_of(handle)->routing.reset();
}

// A finished plan is taken over; true when rows and preview changed.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingPoll(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (!p->routing) return JNI_FALSE;
    return routing_take_result(*p->controller, *p->routing) ? JNI_TRUE : JNI_FALSE;
}

// what: 0 tier, 1 capacity, 2 percussion, 3 usable channel (a = channel 0..15, b = 0/1), 4 select row, 5 destination
// (combo index 0..16), 6 "I understand" checkbox, 7 reset every hand-set part to Automatic, 8 a row's "Plays on" choice
// (a = row, b = combo index 0..16).
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingSet(JNIEnv*, jobject, jlong handle, jint what, jint a, jint b) {
    Player* p = player_of(handle);
    if (!p->routing) return;
    midibn::app::RoutingDialogModel& m = *p->routing->model;
    switch (what) {
    case 0: m.set_tier(a); break;
    case 1: m.set_capacity(a); break;
    case 2: m.set_percussion(a); break;
    case 3: m.set_usable(a, b != 0); break;
    case 4: m.select_row(a); break;
    case 5: m.set_selected_lane_destination(a); break;
    case 6: m.set_lossy_confirmed(a != 0); break;
    case 7: m.reset_manual_destinations(); break;
    case 8: m.set_row_destination(a, b); break;
    default: break;
    }
    routing_start_job(*p->controller, *p->routing);
}

// ---- The redesigned Track routing page's plain words (app/routing_plain_view.h, shared with Windows and
// Linux). All the JNI declarations of the redesign are in this block and in PlayerBridge's "routing plain" block (the
// helpers to_java_array16 and digits16 are in the file's top namespace).

// The result banner and the lines around it, for `elapsedSeconds` of calculation (the page measures it): 0 banner state
// (digit, app::RoutingBannerState), 1 headline, 2 text, 3 intro, 4 channels line, 5 tick box text (empty = hidden),
// 6 the line above Apply (empty while the tick box shows), 7..10 the filter labels "All (N)", "Changed (N)", "Left out (N)",
// "Problems (N)", then three texts per fix button: kind (digit, app::RoutingFix), value, label.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingPlain(JNIEnv* env, jobject, jlong handle, jlong elapsedSeconds) {
    Player* p = player_of(handle);
    std::vector<std::u16string> items;
    if (!p->routing) return to_java_array16(env, items);
    const midibn::app::RoutingDialogModel& m = *p->routing->model;
    const midibn::app::RoutingBanner banner = midibn::app::routing_banner(m, elapsedSeconds);
    items.push_back(digits16(static_cast<int>(banner.state)));
    items.push_back(banner.headline);
    items.push_back(banner.text);
    items.push_back(midibn::app::routing_intro(m));
    items.push_back(midibn::app::routing_channels_summary(m));
    items.push_back(midibn::app::routing_confirmation_text(m));
    items.push_back(midibn::app::routing_apply_note(m));
    const std::array<int32_t, 4> counts = midibn::app::routing_filter_counts(midibn::app::routing_part_rows(m));
    for (int f = 0; f < 4; ++f)
        items.push_back(midibn::app::routing_filter_label(static_cast<midibn::app::RoutingFilter>(f), counts[static_cast<size_t>(f)]));
    for (const midibn::app::RoutingFixButton& fix : banner.fixes) {
        items.push_back(digits16(static_cast<int>(fix.fix)));
        items.push_back(digits16(fix.value));
        items.push_back(fix.label);
    }
    return to_java_array16(env, items);
}

// The parts list, eleven texts per row (row i = the model's row i): part, instrument, instrument tip, notes, notes tip,
// "Plays on" index (-1, 0 Automatic, 1..16), "Plays on" text, what happens, what happens tip, style digit (0 normal,
// 1 unresolved, 2 left out, 3 warning), filter bits (1 changed, 2 left out, 4 problem).
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingPartRows(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    std::vector<std::u16string> items;
    if (p->routing) {
        for (const midibn::app::RoutingPartRow& r : midibn::app::routing_part_rows(*p->routing->model)) {
            items.push_back(r.part);
            items.push_back(r.instrument);
            items.push_back(r.instrument_tip);
            items.push_back(r.notes);
            items.push_back(r.notes_tip);
            items.push_back(digits16(r.plays_on_index));
            items.push_back(r.plays_on);
            items.push_back(r.what_happens);
            items.push_back(r.what_happens_tip);
            items.push_back(digits16(static_cast<int>(r.style)));
            items.push_back(digits16(r.filters));
        }
    }
    return to_java_array16(env, items);
}

// A fix button of the banner (kind = app::RoutingFix, value = its value). True when it changed the settings (a new plan
// starts); false for "Open More choices" and "Show the parts", which the page carries out itself.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingFix(JNIEnv*, jobject, jlong handle, jint kind, jint value) {
    Player* p = player_of(handle);
    if (!p->routing || kind < 0 || kind > 7) return JNI_FALSE;
    midibn::app::RoutingFixButton fix;
    fix.fix = static_cast<midibn::app::RoutingFix>(kind);
    fix.value = value;
    if (!midibn::app::apply_routing_fix(*p->routing->model, fix)) return JNI_FALSE;
    routing_start_job(*p->controller, *p->routing);
    return JNI_TRUE;
}

// The fixed words of the redesigned page, in PlayerBridge.RW_* order: channels question, channels label, keep drums,
// more choices, usable label, fit question, 3 fit choices, 3 explanations, parts heading, 5 columns, 4 filter names,
// details heading, apply, cancel, turn off, turn-off disabled tip, then 17 "Plays on" items (Automatic, Channel 1..16).
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingWords(JNIEnv* env, jclass) {
    using W = midibn::app::RoutingWords;
    std::vector<std::u16string> items = { W::channels_question(), W::channels_label(), W::keep_drums(), W::more_choices(),
        W::usable_label(), W::fit_question() };
    for (int i = 0; i < 3; ++i) items.push_back(W::fit_choice(i));
    for (int i = 0; i < 3; ++i) items.push_back(W::fit_explanation(i));
    items.push_back(W::parts_heading());
    for (int i = 0; i < 5; ++i) items.push_back(W::column(i));
    for (int i = 0; i < 4; ++i) items.push_back(W::filter_name(i));
    items.push_back(W::details_heading());
    items.push_back(W::apply());
    items.push_back(W::cancel());
    items.push_back(W::turn_off());
    items.push_back(W::turn_off_disabled_tip());
    for (int i = 0; i <= 16; ++i) items.push_back(W::plays_on_item(i));
    return to_java_array16(env, items);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingState(JNIEnv* env, jobject, jlong handle, jlongArray numbers, jobjectArray texts) {
    Player* p = player_of(handle);
    jlong n[R_COUNT] = {};
    if (!p->routing) {
        n[R_STALE] = 1;
        env->SetLongArrayRegion(numbers, 0, R_COUNT, n);
        return;
    }
    RoutingSession& s = *p->routing;
    const midibn::app::RoutingDialogModel& m = *s.model;
    n[R_TIER] = m.tier_index();
    n[R_CAPACITY] = m.capacity();
    n[R_PERCUSSION] = m.percussion_index();
    for (int i = 0; i < 16; ++i) {
        if (m.usable()[static_cast<size_t>(i)]) n[R_USABLE_MASK] |= (1L << i);
        if (m.used()[static_cast<size_t>(i)]) n[R_USED_MASK] |= (1L << i);
    }
    n[R_SELECTED] = m.selected_row();
    n[R_DEST_ENABLED] = m.destination_enabled();
    n[R_DEST_INDEX] = m.destination_index();
    n[R_APPLY_ENABLED] = m.apply_enabled();
    n[R_LOSSY_VISIBLE] = m.lossy_confirmation_visible();
    n[R_LOSSY_CHECKED] = m.lossy_confirmation_checked();
    n[R_ORIGINAL_ENABLED] = m.original_enabled();
    n[R_STATUS_ERROR] = m.status_is_error();
    n[R_PENDING] = m.plan_pending();
    n[R_ROW_COUNT] = static_cast<jlong>(m.rows().size());
    n[R_PLAN_SERIAL] = s.plan_serial;
    n[R_STALE] = (p->controller->song() != s.song || p->controller->song_revision() != s.song_revision || !p->controller->track_routing_available()) ? 1 : 0;
    env->SetLongArrayRegion(numbers, 0, R_COUNT, n);
    jstring status = to_java16(env, m.status_text());
    env->SetObjectArrayElement(texts, 0, status);
    env->DeleteLocalRef(status);
    jstring preview = to_java16(env, m.preview());
    env->SetObjectArrayElement(texts, 1, preview);
    env->DeleteLocalRef(preview);
}

// The lane rows, seven texts each: lane, patch, events / notes, destination, status, style digit (0 normal, 1 unresolved,
// 2 omitted, 3 warning), patch description.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingRows(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    const size_t count = p->routing ? p->routing->model->rows().size() : 0;
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(count * 7), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < count; ++i) {
        const midibn::app::RoutingDialogRow& r = p->routing->model->rows()[i];
        const jsize at = static_cast<jsize>(i * 7);
        std::u16string style(1, static_cast<char16_t>(u'0' + static_cast<int>(r.row.style)));
        const std::u16string* fields[7] = { &r.row.lane_text, &r.row.patch_text, &r.row.counts_text, &r.row.destination_text,
                                            &r.row.status_text, &style, &r.patch_tooltip };
        for (int k = 0; k < 7; ++k) {
            jstring js = to_java16(env, *fields[k]);
            env->SetObjectArrayElement(array, at + k, js);
            env->DeleteLocalRef(js);
        }
    }
    return array;
}

// The fixed texts of the page, the desktop window's own wording: introduction, 3 tier items, 2 percussion items, lanes heading,
// preview heading, lane caption, correction help, confirmation text, then 17 destination items.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingTexts(JNIEnv* env, jclass) {
    using T = midibn::app::RoutingDialogTexts;
    std::vector<std::u16string> items;
    items.push_back(T::introduction());
    for (int i = 0; i < 3; ++i) items.push_back(T::tier_item(i));
    for (int i = 0; i < 2; ++i) items.push_back(T::percussion_item(i));
    items.push_back(T::lanes_heading());
    items.push_back(T::preview_heading());
    items.push_back(T::lane_caption());
    items.push_back(T::correction_help());
    items.push_back(T::confirm_text());
    for (int i = 0; i <= 16; ++i) items.push_back(T::destination_item(i));
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(items.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < items.size(); ++i) {
        jstring js = to_java16(env, items[i]);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    return array;
}

// Apply (useOriginal false) or "Use original routing". Returns null when nothing was done (the button is not enabled),
// "" when the route was applied, else the plain error sentence with "Details:" below it.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeRoutingFinish(JNIEnv* env, jobject, jlong handle, jboolean useOriginal) {
    Player* p = player_of(handle);
    if (!p->routing) return nullptr;
    midibn::app::RoutingDialogModel& m = *p->routing->model;
    const bool closes = useOriginal == JNI_TRUE ? m.use_original() : m.apply();
    if (!closes) return nullptr;
    midibn::app::RoutingDialogOutcome outcome = m.outcome();
    midibn::app::PlayerController& c = *p->controller;
    std::string error;
    const bool ok = outcome.kind == midibn::app::RoutingDialogOutcome::UseOriginal
        ? c.apply_track_route(nullptr, false, nullptr, error)
        : c.apply_track_route(outcome.route, outcome.explicitly_confirmed, &outcome.settings, error);
    p->routing.reset();
    if (ok) return to_java(env, std::string());
    return to_java(env, midibn::app::join_error_text(midibn::app::explain_error(error, "The track routing could not be applied.")));
}

// ---- Analysis page (PlayerBridge.analysis*; the model is app::AnalysisWindowModel, as on Windows and Linux)

enum AnalysisNum {
    Y_ATTACHED, Y_ATTACH_REV, Y_TITLE_REV, Y_SUMMARY_REV, Y_INSPECTION_REV, Y_BUSY_REV, Y_RESOLUTION_REV, Y_STATIC_REV,
    Y_STATUS_VISIBLE, Y_PROGRESS_VISIBLE, Y_PROGRESS_PERMILLE, Y_CANCEL_VISIBLE, Y_SEEK_ENABLED, Y_CUSTOM_PENDING, Y_FOLLOW,
    Y_STATS_VISIBLE, Y_EVENT_COUNTS, Y_OVERRIDES, Y_RES_SELECTED, Y_NEXT_WAKE, Y_NEEDS_DYNAMIC, Y_REPAINT, Y_STALE, Y_CUSTOM_US, Y_COUNT
};
enum AnalysisText { YT_TITLE, YT_INSPECTION, YT_STATUS, YT_RES_TIP, YT_HINT, YT_INSPECTION_TABLE, YT_COUNT };

// The inspection table for the phone's page (the plain text above stays for the screen reader): one line per fact,
// "label" TAB "value" for a cell; a note (a full-width line under the table) starts with the control character U+0001.
// An empty string means no table (nothing hovered or pinned: the page shows its placeholder). PlayerBridge.YT_INSPECTION_TABLE
// and AnalysisInspectionTable.java read the same format.
std::string table_field(std::string s) {
    for (size_t k = 0; k < s.size(); ++k) {
        if (s[k] == '\t' || s[k] == '\n') s[k] = ' ';
    }
    return s;
}

std::string inspection_table_lines(const midibn::app::InspectionTable& table) {
    std::string out;
    for (size_t i = 0; i < table.cells.size(); ++i) {
        out += table_field(table.cells[i].label);
        out += '\t';
        out += table_field(table.cells[i].value);
        out += '\n';
    }
    for (size_t i = 0; i < table.notes.size(); ++i) {
        out += '\x01';
        out += table_field(table.notes[i]);
        out += '\n';
    }
    return out;
}
enum AnalysisAction {
    Z_CANCEL, Z_RESOLUTION, Z_CANCEL_CUSTOM, Z_FOLLOW, Z_RESET_ZOOM, Z_STATS, Z_COUNTS, Z_OVERRIDES, Z_SEEK_PIN
};

void analysis_bind(JNIEnv* env, AnalysisSession& s, jobject measurer, jfloat scale, jint text_height) {
    s.release_measurer();
    s.scale = scale > 0.1f ? scale : 1.0f;
    s.text_height = text_height > 4 ? text_height : 14;
    if (measurer) {
        s.measurer = env->NewGlobalRef(measurer);
        jclass cls = env->GetObjectClass(measurer);
        s.width_method = env->GetMethodID(cls, "width", "(Ljava/lang/String;)I");
        env->DeleteLocalRef(cls);
        if (clear_exception(env)) s.release_measurer();
    }
    s.install_hooks();   // the model lays out again with the new font and scale
}

// Opens the page's session (replacing an older one): the graph's font and size are known, so the first analysis already
// uses the right resolution for the plot width. The model then runs on the main thread; its worker wakes the page.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisOpen(JNIEnv* env, jobject, jlong handle, jobject measurer,
                                                                                         jfloat scale, jint textHeight, jint width, jint height) {
    Player* p = player_of(handle);
    p->analysis.reset();
    std::unique_ptr<AnalysisSession> s(new AnalysisSession());
    midibn::app::PlayerController& c = *p->controller;
    midibn::app::AnalysisWindowHost host;
    host.seek = [&c](int64_t microseconds) { c.analysis_seek(microseconds); };
    std::shared_ptr<WakeLink> link = p->link;
    host.wake = [link] {   // the analysis worker thread: ask the page to poll
        std::lock_guard<std::mutex> lock(link->mutex);
        if (!link->bridge || !link->analysis_method) return;
        JNIEnv* e = env_for_thread();
        if (!e) return;
        e->CallVoidMethod(link->bridge, link->analysis_method);
        clear_exception(e);
    };
    s->model.reset(new midibn::app::AnalysisWindowModel(c, host));
    s->model->graph().set_tip_right_reserve(26);   // the zoom bar (43 dp, about 26 canonical pixels) covers the right edge; the cursor read-out stays left of it
    s->model->graph().set_compact_margins(true);   // side margins as small as the top and bottom ones, as on Windows and Linux
    analysis_bind(env, *s, measurer, scale, textHeight);
    s->model->graph_resized(width, height);
    s->model->start();
    p->analysis = std::move(s);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisActive(JNIEnv*, jobject, jlong handle) {
    return player_of(handle)->analysis ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisClose(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (p->analysis) p->analysis->model->close();
    p->analysis.reset();
}

// A new page object (a rotation) takes over the session: its font, scale and size.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisBindView(JNIEnv* env, jobject, jlong handle, jobject measurer,
                                                                                         jfloat scale, jint textHeight) {
    Player* p = player_of(handle);
    if (p->analysis) analysis_bind(env, *p->analysis, measurer, scale, textHeight);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisRefresh(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (!p->analysis) return;
    p->analysis->model->on_refresh();
    p->analysis->model->poll();
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisState(JNIEnv* env, jobject, jlong handle, jlongArray numbers, jobjectArray texts) {
    Player* p = player_of(handle);
    jlong n[Y_COUNT] = {};
    if (!p->analysis) {
        n[Y_STALE] = 1;
        env->SetLongArrayRegion(numbers, 0, Y_COUNT, n);
        return;
    }
    midibn::app::AnalysisWindowModel& m = *p->analysis->model;
    midibn::app::WorkloadGraphModel& g = m.graph();
    const midibn::app::AnalysisBusyView& busy = m.busy_view();
    n[Y_ATTACHED] = m.attached();
    n[Y_ATTACH_REV] = static_cast<jlong>(m.attach_revision());
    n[Y_TITLE_REV] = static_cast<jlong>(m.title_revision());
    n[Y_SUMMARY_REV] = static_cast<jlong>(m.summary_revision());
    n[Y_INSPECTION_REV] = static_cast<jlong>(m.inspection_revision());
    n[Y_BUSY_REV] = static_cast<jlong>(m.busy_revision());
    n[Y_RESOLUTION_REV] = static_cast<jlong>(m.resolution_revision());
    n[Y_STATIC_REV] = static_cast<jlong>(g.static_revision());
    n[Y_STATUS_VISIBLE] = busy.status_visible;
    n[Y_PROGRESS_VISIBLE] = busy.progress_visible;
    n[Y_PROGRESS_PERMILLE] = busy.progress_permille;
    n[Y_CANCEL_VISIBLE] = busy.cancel_visible;
    n[Y_SEEK_ENABLED] = m.attached() && m.seek_to_pin_enabled();
    n[Y_CUSTOM_PENDING] = m.custom_prompt_pending();
    n[Y_FOLLOW] = static_cast<jlong>(g.follow());
    n[Y_STATS_VISIBLE] = g.playback_statistics_visible();
    n[Y_EVENT_COUNTS] = m.show_event_counts();
    n[Y_OVERRIDES] = m.project_forced_overrides();
    n[Y_RES_SELECTED] = m.resolution().selected_index();
    n[Y_CUSTOM_US] = static_cast<jlong>(m.resolution().custom_microseconds() > 0 ? m.resolution().custom_microseconds() : midibn::app::kCustomResolutionDefaultMicroseconds);
    n[Y_NEXT_WAKE] = m.next_wake_milliseconds();
    n[Y_NEEDS_DYNAMIC] = g.needs_dynamic_update();
    n[Y_REPAINT] = g.take_repaint_request();
    env->SetLongArrayRegion(numbers, 0, Y_COUNT, n);
    const std::string strings[YT_COUNT] = { m.title(), m.inspection_text(), busy.status_text, m.resolution().tooltip(), g.tooltip_text(-1, -1), inspection_table_lines(m.inspection_table()) };
    for (int i = 0; i < YT_COUNT; ++i) {
        jstring js = to_java(env, strings[i]);
        env->SetObjectArrayElement(texts, i, js);
        env->DeleteLocalRef(js);
    }
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisSize(JNIEnv*, jobject, jlong handle, jint width, jint height) {
    Player* p = player_of(handle);
    if (p->analysis) p->analysis->model->graph_resized(width, height);
}

// kind: 0 down, 1 move, 2 up, 3 double tap, 4 wheel (delta 120 per step zoomed in), 5 pointer left.
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisPointer(JNIEnv*, jobject, jlong handle, jint kind, jint x, jint y, jint delta) {
    Player* p = player_of(handle);
    if (!p->analysis) return;
    midibn::app::AnalysisWindowModel& m = *p->analysis->model;
    switch (kind) {
    case 0: m.graph_mouse_down(x, y); break;
    case 1: m.graph_mouse_move(x, y); break;
    case 2: m.graph_mouse_up(x, y); break;
    case 3: m.graph_double_click(x, y); break;
    case 4: m.graph_wheel(x, y, delta); break;
    case 5: m.graph_mouse_leave(); break;
    default: break;
    }
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisStep(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (!p->analysis) return JNI_FALSE;
    const bool repaint = p->analysis->model->graph_dynamic_update();
    return (repaint || p->analysis->model->graph().take_repaint_request()) ? JNI_TRUE : JNI_FALSE;
}

// The frame as drawing steps (see GraphOp); the texts of text steps go to texts[0].
JNIEXPORT jintArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisFrame(JNIEnv* env, jobject, jlong handle, jboolean dynamic, jobjectArray textsOut) {
    Player* p = player_of(handle);
    GraphOps ops;
    if (p->analysis) {
        AnalysisSession& s = *p->analysis;
        if (dynamic == JNI_TRUE) analysis_dynamic_ops(s, ops);
        else analysis_static_ops(s, s.model->graph().client_width(), s.model->graph().client_height(), ops);
    }
    jintArray array = env->NewIntArray(static_cast<jsize>(ops.ops.size()));
    if (!ops.ops.empty()) env->SetIntArrayRegion(array, 0, static_cast<jsize>(ops.ops.size()), ops.ops.data());
    jobjectArray strings = env->NewObjectArray(static_cast<jsize>(ops.texts.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < ops.texts.size(); ++i) {
        jstring js = to_java(env, ops.texts[i]);
        env->SetObjectArrayElement(strings, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    env->SetObjectArrayElement(textsOut, 0, strings);
    env->DeleteLocalRef(strings);
    return array;
}

JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisResolution(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    std::vector<std::string> items;
    if (p->analysis) items = p->analysis->model->resolution().items();
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(items.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < items.size(); ++i) {
        jstring js = to_java(env, items[i]);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    return array;
}

JNIEXPORT jintArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisHeadings(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    std::vector<jint> pairs;
    if (p->analysis) {
        for (const midibn::app::SummaryHeadingSpan& span : midibn::app::find_summary_headings(p->analysis->model->summary_text())) {
            pairs.push_back(static_cast<jint>(span.start));
            pairs.push_back(static_cast<jint>(span.length));
        }
    }
    jintArray array = env->NewIntArray(static_cast<jsize>(pairs.size()));
    if (!pairs.empty()) env->SetIntArrayRegion(array, 0, static_cast<jsize>(pairs.size()), pairs.data());
    return array;
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisRawSummary(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    return to_java(env, p->analysis ? p->analysis->model->summary_text() : std::string());
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisTooltip(JNIEnv* env, jobject, jlong handle, jint x, jint y) {
    Player* p = player_of(handle);
    return to_java(env, p->analysis ? p->analysis->model->graph().tooltip_text(x, y) : std::string());
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisAction(JNIEnv*, jobject, jlong handle, jint what, jint value) {
    Player* p = player_of(handle);
    if (!p->analysis) return;
    midibn::app::AnalysisWindowModel& m = *p->analysis->model;
    switch (what) {
    case Z_CANCEL: m.cancel_calculation(); break;
    case Z_RESOLUTION: m.select_resolution(value); break;
    case Z_CANCEL_CUSTOM: m.cancel_custom_resolution(); break;
    case Z_FOLLOW: m.set_follow(static_cast<midibn::app::FollowTarget>(value)); break;
    case Z_RESET_ZOOM: m.reset_zoom(); break;
    case Z_STATS: m.set_playback_statistics_visible(value != 0); break;
    case Z_COUNTS: m.set_show_event_counts(value != 0); break;
    case Z_OVERRIDES: m.set_project_forced_overrides(value != 0); break;
    case Z_SEEK_PIN: m.seek_to_pin(); break;
    default: break;
    }
}

// The typed interval (milliseconds). Null: accepted; else the plain sentence for the message box.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisCustom(JNIEnv* env, jobject, jlong handle, jstring milliseconds) {
    Player* p = player_of(handle);
    if (!p->analysis) return to_java(env, "No MIDI file is available.");
    std::string error;
    if (p->analysis->model->apply_custom_resolution(from_java(env, milliseconds), error)) return nullptr;
    return to_java(env, error);
}

JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeAnalysisTexts(JNIEnv* env, jclass) {
    const char* items[5] = { midibn::app::kCustomResolutionTitle, midibn::app::kCustomResolutionLabel, midibn::app::kCustomResolutionNote,
                             midibn::app::kCustomResolutionInvalidTitle, midibn::app::kInspectionPlaceholder };
    jobjectArray array = env->NewObjectArray(5, env->FindClass("java/lang/String"), nullptr);
    for (int i = 0; i < 5; ++i) {
        jstring js = to_java(env, items[i]);
        env->SetObjectArrayElement(array, i, js);
        env->DeleteLocalRef(js);
    }
    return array;
}

// ---- Channels page (PlayerBridge.channels*; the model is app::ChannelSession, as on Windows and Linux)

enum ChannelsNum {
    CN_DETACHED, CN_VIEW_REV, CN_FOLLOW_UP, CN_HAS_SNAPSHOT, CN_ED_OPEN, CN_ED_CHANNEL, CN_ED_COLUMN, CN_ED_FORCED, CN_ED_HISTORICAL,
    CN_ED_TYPING, CN_ED_BOLD, CN_ED_SCRUBBING, CN_ED_MIN, CN_ED_MAX, CN_ED_COARSE_PX, CN_ED_FINE_PX, CN_ED_TOGGLE, CN_ED_VALUE,
    CN_ED_OFFSET, CN_ED_ENABLED, CN_SEL_MASK, CN_SEL_PARTIAL, CN_SONG_ON, CN_COUNT
};
enum ChannelsText { CT_TITLE, CT_DETACHED, CT_ED_FLAT, CT_ED_TOOLTIP, CT_ED_ERROR, CT_ED_TYPING, CT_ED_CELL_TIP, CT_COUNT };
enum ChannelsEditorOp {
    ED_SCRUB_DOWN, ED_SCRUB_MOVE, ED_SCRUB_UP, ED_STEP, ED_BEGIN_TYPING, ED_COMMIT, ED_ABANDON, ED_ADJUST, ED_AUTO, ED_CLOSE
};

jobjectArray strings_to_java(JNIEnv* env, const std::vector<std::string>& list) {
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(list.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < list.size(); ++i) {
        jstring js = to_java(env, list[i]);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    return array;
}

std::string channels_file_name(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

midibn::app::ChannelSongInfo channels_info(midibn::app::PlayerController& c) {
    midibn::app::ChannelSongInfo info;
    info.loading = c.loading();
    info.has_song = c.has_song();
    info.file_name = channels_file_name(c.song_path());
    info.song_revision = c.song_revision();
    info.absent_message = c.no_song_message();
    info.chase_enabled = c.chase_enabled();
    info.position_us = c.playback_position_for_readouts();
    info.source = c.effective_song().get();
    return info;
}

// Moves what the session reports (changed cells, tips) into the page's mailboxes.
void channels_absorb(ChannelsSession& s) {
    const midibn::app::ChannelGridChanges changes = s.session->take_changes();
    for (size_t r = 0; r < 16; ++r) s.dirty[r] = static_cast<uint16_t>(s.dirty[r] | changes.rows[r]);
    std::vector<midibn::app::ChannelFeedback> fb = s.session->take_feedback();
    s.feedback.insert(s.feedback.end(), fb.begin(), fb.end());
}

// Opens the page's session (replacing an older one) for the loaded song; false when no file is loaded.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsOpen(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    p->channels.reset();
    midibn::app::PlayerController& c = *p->controller;
    if (!c.has_song()) return JNI_FALSE;
    std::unique_ptr<ChannelsSession> s(new ChannelsSession());
    s->access.reset(new midibn::app::PlaybackEngineChannels(c.engine()));
    midibn::app::ChannelSession::Host host;
    host.engine = s->access.get();
    host.culture = c.culture();
    std::shared_ptr<WakeLink> link = p->link;
    host.wake = [link] {   // the engine's thread: ask the page to take the completion
        std::lock_guard<std::mutex> lock(link->mutex);
        if (!link->bridge || !link->channels_method) return;
        JNIEnv* e = env_for_thread();
        if (!e) return;
        e->CallVoidMethod(link->bridge, link->channels_method);
        clear_exception(e);
    };
    midibn::app::PlayerController* controller = &c;
    host.overrides_changed = [controller] { controller->notify_overrides_changed(); };   // Analysis shows the forced values
    s->session.reset(new midibn::app::ChannelSession(host));
    c.take_channel_control_failures();   // a failure reported before this page existed is not its business
    s->session->start(channels_info(c));
    channels_absorb(*s);
    p->channels = std::move(s);
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsActive(JNIEnv*, jobject, jlong handle) {
    return player_of(handle)->channels ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsClose(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (p->channels) p->channels->session->stop();   // monitoring off, as closing the desktop window
    p->channels.reset();
}

// The player refreshed, or a completion or the follow-up timer asks: failures, song changes, readouts, the newest snapshot.
// followUp: the page's short timer fired (the shared session counts it down).
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsRefresh(JNIEnv*, jobject, jlong handle, jboolean followUp) {
    Player* p = player_of(handle);
    if (!p->channels) return;
    ChannelsSession& s = *p->channels;
    midibn::app::PlayerController& c = *p->controller;
    std::vector<midibn::app::ChannelControlFailure> failures = c.take_channel_control_failures();
    for (size_t i = 0; i < failures.size(); ++i)
        s.session->control_failed(failures[i].channel, failures[i].attribute, failures[i].message, failures[i].is_mute);
    s.session->sync(channels_info(c));
    s.session->pump();
    if (followUp) s.session->follow_up_tick();
    channels_absorb(s);
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsState(JNIEnv* env, jobject, jlong handle, jlongArray numbers, jobjectArray texts) {
    Player* p = player_of(handle);
    jlong n[CN_COUNT] = {};
    std::string t[CT_COUNT];
    if (p->channels) {
        ChannelsSession& s = *p->channels;
        const midibn::app::ChannelGridModel& m = s.session->model();
        const midibn::app::ChannelEditor& ed = s.session->editor();
        n[CN_DETACHED] = m.detached() ? 1 : 0;
        n[CN_VIEW_REV] = static_cast<jlong>(s.session->view_revision());
        n[CN_FOLLOW_UP] = s.session->follow_up_active() ? 1 : 0;
        n[CN_HAS_SNAPSHOT] = m.has_snapshot() ? 1 : 0;
        n[CN_SEL_MASK] = s.session->selection().mask();
        n[CN_SEL_PARTIAL] = s.session->presets_cover_selection() ? 1 : 0;
        n[CN_SONG_ON] = s.session->show_song_values() ? 1 : 0;
        t[CT_TITLE] = m.title();
        t[CT_DETACHED] = m.detached_message();
        if (ed.is_open()) {
            const midibn::app::ChannelEditorSpec& spec = ed.spec();
            n[CN_ED_OPEN] = 1;
            n[CN_ED_CHANNEL] = spec.channel;
            n[CN_ED_COLUMN] = midibn::app::channel_column_for_attribute(spec.attribute);
            n[CN_ED_FORCED] = ed.forced() ? 1 : 0;
            n[CN_ED_HISTORICAL] = spec.historical ? 1 : 0;
            n[CN_ED_TYPING] = ed.typing() ? 1 : 0;
            n[CN_ED_BOLD] = ed.bold() ? 1 : 0;
            n[CN_ED_SCRUBBING] = ed.scrubbing() ? 1 : 0;
            n[CN_ED_MIN] = spec.minimum;
            n[CN_ED_MAX] = spec.maximum;
            n[CN_ED_COARSE_PX] = spec.coarse_pixels;
            n[CN_ED_FINE_PX] = spec.fine_pixels;
            n[CN_ED_TOGGLE] = (spec.minimum == 0 && spec.maximum == 1) ? 1 : 0;
            n[CN_ED_VALUE] = ed.value();
            n[CN_ED_OFFSET] = spec.display_offset;
            n[CN_ED_ENABLED] = (spec.channel >= 0 && spec.channel < 16 && m.channel_state(spec.channel).enabled) ? 1 : 0;
            t[CT_ED_FLAT] = ed.flat_text();
            t[CT_ED_TOOLTIP] = ed.tooltip();
            t[CT_ED_ERROR] = ed.last_error();
            t[CT_ED_TYPING] = ed.typing_text();
            if (spec.channel >= 0 && spec.channel < 16) t[CT_ED_CELL_TIP] = m.cell(spec.channel, static_cast<int>(n[CN_ED_COLUMN])).tooltip;
        }
    }
    env->SetLongArrayRegion(numbers, 0, CN_COUNT, n);
    for (int i = 0; i < CT_COUNT; ++i) {
        jstring js = to_java(env, t[i]);
        env->SetObjectArrayElement(texts, i, js);
        env->DeleteLocalRef(js);
    }
}

// The cells: styles[0..255] = colour (0 normal, 1 forced, 2 historical) | font << 2 (0 regular, 1 bold, 2 italic) | pending << 4;
// styles[256..271] = 1 for an enabled channel; styles[272..287] = the cells changed since the last call (bit c of row r), taken.
// The result holds the text of the changed cells at index row * 16 + column (null elsewhere).
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsCells(JNIEnv* env, jobject, jlong handle, jintArray styles) {
    Player* p = player_of(handle);
    jobjectArray out = env->NewObjectArray(256, env->FindClass("java/lang/String"), nullptr);
    if (!p->channels) return out;
    ChannelsSession& s = *p->channels;
    const midibn::app::ChannelGridModel& m = s.session->model();
    jint v[288] = {};
    for (int r = 0; r < 16; ++r) {
        v[256 + r] = m.row_enabled(r) ? 1 : 0;
        v[272 + r] = s.dirty[static_cast<size_t>(r)];
        for (int col = 0; col < midibn::app::kChannelColumnCount; ++col) {
            const midibn::app::ChannelCell& cell = m.cell(r, col);
            v[r * 16 + col] = static_cast<int>(cell.color) | (static_cast<int>(cell.font) << 2) | (cell.pending ? 16 : 0);
            if ((s.dirty[static_cast<size_t>(r)] >> col) & 1) {
                // the second line (the song value of a forced cell) follows a line break
                jstring js = to_java(env, cell.song_line.empty() ? cell.text : cell.text + "\n" + cell.song_line);
                env->SetObjectArrayElement(out, r * 16 + col, js);
                env->DeleteLocalRef(js);
            }
        }
    }
    s.dirty.fill(0);
    env->SetIntArrayRegion(styles, 0, 288, v);
    return out;
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsCellTooltip(JNIEnv* env, jobject, jlong handle, jint row, jint column) {
    Player* p = player_of(handle);
    if (!p->channels || row < 0 || row >= 16 || column < 0 || column >= midibn::app::kChannelColumnCount) return to_java(env, "");
    return to_java(env, p->channels->session->model().cell(row, column).tooltip);
}

// Per column: caption, tooltip, canonical width (a number as text), "1" when it is an editable attribute column.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsColumns(JNIEnv* env, jclass) {
    const int n = midibn::app::kChannelColumnCount;
    jobjectArray array = env->NewObjectArray(n * 4, env->FindClass("java/lang/String"), nullptr);
    for (int i = 0; i < n; ++i) {
        const midibn::app::ChannelColumnInfo& info = midibn::app::channel_column_info(i);
        const std::string items[4] = { info.caption, info.tooltip, std::to_string(info.canonical_width), info.is_attribute ? "1" : "0" };
        for (int k = 0; k < 4; ++k) {
            jstring js = to_java(env, items[k]);
            env->SetObjectArrayElement(array, i * 4 + k, js);
            env->DeleteLocalRef(js);
        }
    }
    return array;
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsExplanation(JNIEnv* env, jclass) {
    return to_java(env, midibn::app::ChannelGridModel::explanation());
}

// The tips and the status line the session wants shown, as groups of five: kind ("0" cell tip, "1" status), channel, column,
// text, milliseconds.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsFeedback(JNIEnv* env, jobject, jlong handle) {
    Player* p = player_of(handle);
    std::vector<midibn::app::ChannelFeedback> items;
    if (p->channels) items.swap(p->channels->feedback);
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(items.size() * 5), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < items.size(); ++i) {
        const midibn::app::ChannelFeedback& f = items[i];
        const std::string parts[5] = { f.kind == midibn::app::ChannelFeedback::CellTip ? "0" : "1", std::to_string(f.channel), std::to_string(f.column),
                                       f.text, std::to_string(f.milliseconds) };
        for (int k = 0; k < 5; ++k) {
            jstring js = to_java(env, parts[k]);
            env->SetObjectArrayElement(array, static_cast<jsize>(i * 5 + static_cast<size_t>(k)), js);
            env->DeleteLocalRef(js);
        }
    }
    return array;
}

// A touch on a cell. kind 0: a tap (the Ch cell enables or disables the channel; an attribute cell opens the editor);
// 1: a long press (the right-click of the desktop: hand a forced value back to Auto, or restore one source value). Returns
// true when the editor was opened.
JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsCell(JNIEnv*, jobject, jlong handle, jint row, jint column, jint kind) {
    Player* p = player_of(handle);
    if (!p->channels) return JNI_FALSE;
    ChannelsSession& s = *p->channels;
    const bool opened = s.session->cell_mouse_down(row, column, kind == 1 ? midibn::app::ChannelSession::Button::Right : midibn::app::ChannelSession::Button::Left, 0, 0,
        std::string(), kind == 2, false);   // 2: a Ch cell while channels are selected (the desktop's Ctrl+click)
    s.scrub_x = 0;
    channels_absorb(s);
    return opened ? JNI_TRUE : JNI_FALSE;
}

// ---- selection, song values and presets of the Channels page (items 1 to 3)

// A tap on a column heading (the Ch heading selects all channels, or clears the selection when all are selected).
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsHeader(JNIEnv*, jobject, jlong handle, jint column) {
    Player* p = player_of(handle);
    if (!p->channels) return;
    p->channels->session->header_clicked(column);
    channels_absorb(*p->channels);
}

JNIEXPORT jboolean JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsClearSelection(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (!p->channels) return JNI_FALSE;
    const bool had = p->channels->session->clear_selection();
    channels_absorb(*p->channels);
    return had ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsSongValues(JNIEnv*, jobject, jlong handle, jboolean on) {
    Player* p = player_of(handle);
    if (!p->channels) return;
    p->channels->session->set_show_song_values(on == JNI_TRUE);
    channels_absorb(*p->channels);
}

// How many changes channel `row` has, and undoing them (-1: all sixteen).
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsChanges(JNIEnv*, jobject, jlong handle, jint row) {
    Player* p = player_of(handle);
    int n = 0;
    if (p->channels)
        for (int r = 0; r < 16; ++r)
            if (row < 0 || r == row) n += p->channels->session->model().channel_changes(r);
    return n;
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsUndoChanges(JNIEnv*, jobject, jlong handle, jint row) {
    Player* p = player_of(handle);
    if (!p->channels) return;
    p->channels->session->undo_changes(row);
    channels_absorb(*p->channels);
}

// ---- "Adjust channels" (channels_adjust.h): `channels` has bit 0 for channel 1

// numbers[0] = 1 when the numbers can be changed now, then ADJ_FIELDS for each of the five numbers; the result: their texts.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsAdjust(JNIEnv* env, jobject, jlong handle, jint channels, jint value, jintArray numbers) {
    Player* p = player_of(handle);
    midibn::android::AdjustState s;
    if (p->channels) s = midibn::android::adjust_state(p->channels->session->model(), static_cast<uint16_t>(channels), value);
    const jint ready = s.ready ? 1 : 0;
    if (env->GetArrayLength(numbers) > static_cast<jsize>(s.numbers.size())) {
        env->SetIntArrayRegion(numbers, 0, 1, &ready);
        env->SetIntArrayRegion(numbers, 1, static_cast<jsize>(s.numbers.size()), s.numbers.data());
    }
    return strings_to_java(env, std::vector<std::string>(s.texts.begin(), s.texts.end()));
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsAdjustSet(JNIEnv* env, jobject, jlong handle, jint channels, jint value, jint number, jint n) {
    Player* p = player_of(handle);
    if (!p->channels) return to_java(env, "");
    const std::string error = midibn::android::adjust_set(*p->channels->session, static_cast<uint16_t>(channels), value, number, n);
    channels_absorb(*p->channels);
    return to_java(env, error);
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsAdjustType(JNIEnv* env, jobject, jlong handle, jint channels, jint value, jint number, jstring text) {
    Player* p = player_of(handle);
    if (!p->channels) return to_java(env, "");
    const std::string error = midibn::android::adjust_type(*p->channels->session, static_cast<uint16_t>(channels), value, number, from_java(env, text));
    channels_absorb(*p->channels);
    return to_java(env, error);
}

JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsAdjustCommon(JNIEnv* env, jobject, jlong handle, jint channels, jint value, jint number) {
    Player* p = player_of(handle);
    std::vector<std::string> list;
    if (p->channels) list = midibn::android::adjust_common(p->channels->session->model(), static_cast<uint16_t>(channels), value, number);
    return strings_to_java(env, list);
}

JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsAdjustNames(JNIEnv* env, jclass) {
    return strings_to_java(env, midibn::android::adjust_names());
}

// The value of the list that a column of the table shows; -1: none (the picked value stays).
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsAdjustColumn(JNIEnv*, jclass, jint column) {
    return midibn::app::channel_adjust_value_for_column(column);
}

// every cell counts as changed, so a page built again for this session gets all the texts (cells are handed over once).
JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsMarkAllChanged(JNIEnv*, jobject, jlong handle) {
    Player* p = player_of(handle);
    if (!p->channels) return;
    p->channels->dirty.fill(0xFFFF);
}

// The names of the built-in presets, in the order of builtin_channel_presets().
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsBuiltinPresets(JNIEnv* env, jclass) {
    const std::vector<midibn::app::ChannelPreset> list = midibn::app::builtin_channel_presets();
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(list.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < list.size(); ++i) {
        jstring js = to_java(env, list[i].name);
        env->SetObjectArrayElement(array, static_cast<jsize>(i), js);
        env->DeleteLocalRef(js);
    }
    return array;
}

// Applies a built-in preset (builtin >= 0) or the stored preset line. mode 0: release other forced values first, 1: add on top.
// Returns an error sentence (empty: none); the session posts its own status line.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsApplyPreset(JNIEnv* env, jobject, jlong handle, jint builtin, jstring line, jint mode) {
    Player* p = player_of(handle);
    if (!p->channels) return to_java(env, "");
    midibn::app::ChannelPreset preset;
    if (builtin >= 0) {
        const std::vector<midibn::app::ChannelPreset> list = midibn::app::builtin_channel_presets();
        if (static_cast<size_t>(builtin) >= list.size()) return to_java(env, "");
        preset = list[static_cast<size_t>(builtin)];
    } else if (!midibn::app::parse_channel_preset(from_java(env, line), preset)) {
        return to_java(env, "That preset could not be read.");
    }
    const midibn::app::PresetApplyResult r = p->channels->session->apply_preset(preset, mode == 1 ? midibn::app::PresetMode::AddOnTop : midibn::app::PresetMode::ReleaseOthersFirst);
    channels_absorb(*p->channels);
    return to_java(env, r.error);
}

// What "Save current as" records (the selected channels, or all 16), as the stored line.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsCapturePreset(JNIEnv* env, jobject, jlong handle, jstring name) {
    Player* p = player_of(handle);
    if (!p->channels) return to_java(env, "");
    return to_java(env, midibn::app::serialize_channel_preset(p->channels->session->capture_preset(midibn::app::clean_preset_name(from_java(env, name)))));
}

// The name inside a stored preset line, or "" when the line is not a well-formed preset.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsPresetName(JNIEnv* env, jclass, jstring line) {
    midibn::app::ChannelPreset preset;
    if (!midibn::app::parse_channel_preset(from_java(env, line), preset)) return to_java(env, "");
    return to_java(env, preset.name);
}

// The stored line with another name ("" when the line or the name is not usable).
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsRenamePreset(JNIEnv* env, jclass, jstring line, jstring name) {
    midibn::app::ChannelPreset preset;
    if (!midibn::app::parse_channel_preset(from_java(env, line), preset)) return to_java(env, "");
    const std::string clean = midibn::app::clean_preset_name(from_java(env, name));
    if (clean.empty()) return to_java(env, "");
    preset.name = clean;
    return to_java(env, midibn::app::serialize_channel_preset(preset));
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsCleanPresetName(JNIEnv* env, jclass, jstring name) {
    return to_java(env, midibn::app::clean_preset_name(from_java(env, name)));
}

// Preset files (the same text as the Windows player's Export and Import): the file text of the stored lines, and the stored lines of a file text.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsExportPresets(JNIEnv* env, jclass, jobjectArray lines) {
    std::vector<midibn::app::ChannelPreset> list;
    const jsize n = lines ? env->GetArrayLength(lines) : 0;
    for (jsize i = 0; i < n; ++i) {
        jstring js = static_cast<jstring>(env->GetObjectArrayElement(lines, i));
        midibn::app::ChannelPreset preset;
        if (midibn::app::parse_channel_preset(from_java(env, js), preset)) list.push_back(preset);
        env->DeleteLocalRef(js);
    }
    return to_java(env, midibn::app::export_channel_presets(list));
}

// Element 0 is the number of lines that could not be read (as text); the other elements are the stored lines of the presets read.
JNIEXPORT jobjectArray JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsImportPresets(JNIEnv* env, jclass, jstring text) {
    int bad = 0;
    const std::vector<midibn::app::ChannelPreset> list = midibn::app::import_channel_presets(from_java(env, text), bad);
    jobjectArray array = env->NewObjectArray(static_cast<jsize>(list.size() + 1), env->FindClass("java/lang/String"), nullptr);
    jstring first = to_java(env, std::to_string(bad));
    env->SetObjectArrayElement(array, 0, first);
    env->DeleteLocalRef(first);
    for (size_t i = 0; i < list.size(); ++i) {
        jstring js = to_java(env, midibn::app::serialize_channel_preset(list[i]));
        env->SetObjectArrayElement(array, static_cast<jsize>(i + 1), js);
        env->DeleteLocalRef(js);
    }
    return array;
}

// The open editor (the shared ChannelEditor). Returns an error sentence (empty: none) or, for BEGIN_TYPING and ADJUST, the text.
//   SCRUB_DOWN       a finger went down on the drag strip
//   SCRUB_MOVE       a = sideways movement in canonical pixels since the last call, b = 1 fine (the desktop's Shift)
//   SCRUB_UP         the finger lifted
//   STEP             a = +1 or -1, b = 1 fine: one step, as the drag gives
//   BEGIN_TYPING     the text to edit
//   COMMIT           text = the typed text (Enter)
//   ABANDON          Escape
//   ADJUST           a = +1 or -1, text = the typed text (Up / Down while typing)
//   AUTO             the right-click: hand a forced value back to Auto, or restore one source value
//   CLOSE            a = 1: apply typed text first (the desktop's focus loss); 0: drop it
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsEditor(JNIEnv* env, jobject, jlong handle, jint what, jint a, jint b, jstring text) {
    Player* p = player_of(handle);
    if (!p->channels) return to_java(env, "");
    ChannelsSession& s = *p->channels;
    midibn::app::ChannelEditor& ed = s.session->editor();
    std::string result;
    if (ed.is_open()) {
        switch (what) {
        case ED_SCRUB_DOWN:
            ed.pointer_down(0, 0);
            s.scrub_x = 0;
            break;
        case ED_SCRUB_MOVE: {
            const int target = s.scrub_x + a;
            midibn::app::ChannelEditor::PointerResult r = ed.pointer_move(target, 0, b != 0, true);
            if (r.warp) {   // the desktop moves the pointer back to its anchor; the finger cannot, so the same position is reported
                s.scrub_x = r.warp_x;
                ed.pointer_move(r.warp_x, r.warp_y, b != 0, true);
            } else {
                s.scrub_x = target;
            }
            result = r.error;
            break;
        }
        case ED_SCRUB_UP:
            if (ed.scrubbing()) ed.pointer_up(); else ed.end_gesture();
            break;
        case ED_STEP: {
            const midibn::app::ChannelEditorSpec& spec = ed.spec();
            midibn::app::ChannelEditor::PointerResult r = ed.scrub_by((a < 0 ? -1 : 1) * (b != 0 ? spec.fine_pixels : spec.coarse_pixels), b != 0);
            result = r.error;
            break;
        }
        case ED_BEGIN_TYPING:
            result = ed.begin_typing();
            break;
        case ED_COMMIT:
            result = ed.commit_typed(from_java(env, text), true).error;
            break;
        case ED_ABANDON:
            ed.abandon_typing();
            break;
        case ED_ADJUST:
            result = ed.adjust_typed(from_java(env, text), a < 0 ? -1 : 1);
            break;
        case ED_AUTO: {
            midibn::app::ChannelEditor::RightClickResult r = ed.right_click();
            if (r.close) ed.close(false);
            result = r.error;
            break;
        }
        case ED_CLOSE:
            s.session->hide_editor(a != 0, from_java(env, text));
            break;
        default: break;
        }
    }
    channels_absorb(s);
    return to_java(env, result);
}

// The next cell for a key (the desktop's keyboard rules, from the shared code): key = ChannelNavKey ordinal, pageRows the rows
// visible at once. Returns row * 16 + column.
JNIEXPORT jint JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeChannelsNavigate(JNIEnv*, jclass, jint row, jint column, jint key, jint pageRows) {
    midibn::app::ChannelCellPosition from;
    from.row = row;
    from.column = column;
    midibn::app::ChannelCellPosition to = midibn::app::channel_navigate(from, static_cast<midibn::app::ChannelNavKey>(key), pageRows);
    return to.row * 16 + to.column;
}

// ---- Help (static: no player needed)

JNIEXPORT jint JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeHelpTopicCount(JNIEnv*, jclass) {
    return midibn::app::kHelpTopicCount;
}

JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeHelpTitle(JNIEnv* env, jclass, jint topic) {
    return to_java(env, midibn::app::help_topic_title(static_cast<midibn::app::HelpTopic>(topic)));
}

// The shared Help markup (see help_text.h), in the Android wording.
JNIEXPORT jstring JNICALL Java_org_midibottleneck_core_PlayerBridge_nativeHelpText(JNIEnv* env, jclass, jint topic) {
    return to_java(env, midibn::app::help_text(static_cast<midibn::app::HelpTopic>(topic), midibn::app::HelpPlatform::Android));
}

// ---- the shared display adapter: PlayerBridge.RefreshPacing is a shell over it. Main thread only.

JNIEXPORT jlong JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePacingCreate(JNIEnv*, jclass, jint processors, jint screenHz) {
    return reinterpret_cast<jlong>(new (std::nothrow) midibn::app::DisplayPacingShell(processors, screenHz));
}

JNIEXPORT void JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePacingDestroy(JNIEnv*, jclass, jlong pacing) {
    delete reinterpret_cast<midibn::app::DisplayPacingShell*>(pacing);
}

JNIEXPORT jlong JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePacingState(JNIEnv*, jclass, jlong pacing) {
    midibn::app::DisplayPacingShell* p = reinterpret_cast<midibn::app::DisplayPacingShell*>(pacing);
    return p ? p->state() : 0;
}

JNIEXPORT jlong JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePacingBeginRun(JNIEnv*, jclass, jlong pacing, jlong nowNs) {
    midibn::app::DisplayPacingShell* p = reinterpret_cast<midibn::app::DisplayPacingShell*>(pacing);
    return p ? p->begin_run(nowNs) : 0;
}

// Without the adapter (out of memory) every frame runs an update at tier 0, as on a screen the rule never slowed.
JNIEXPORT jlong JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePacingFrame(JNIEnv*, jclass, jlong pacing, jlong nowNs, jlong overrunNs, jint screenHz) {
    midibn::app::DisplayPacingShell* p = reinterpret_cast<midibn::app::DisplayPacingShell*>(pacing);
    return p ? p->frame(nowNs, overrunNs, screenHz) : midibn::app::DisplayPacingShell::StateRun;
}

JNIEXPORT jlong JNICALL Java_org_midibottleneck_core_PlayerBridge_nativePacingEndUpdate(JNIEnv*, jclass, jlong pacing, jlong nowNs, jlong movingNs, jlong statisticsNs, jlong lagUs, jlong drawingThreadNs) {
    midibn::app::DisplayPacingShell* p = reinterpret_cast<midibn::app::DisplayPacingShell*>(pacing);
    return p ? p->end_update(nowNs, movingNs, statisticsNs, lagUs, drawingThreadNs) : 0;
}

} // extern "C"

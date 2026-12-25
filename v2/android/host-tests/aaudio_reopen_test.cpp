// Host test of the AAudio output's repair after a disconnect: the real aaudio_audio_sink.cpp on a pretend AAudio.
// A phone can end a stream a second time while the replacement is still being started (Bluetooth headphones that connect change
// the route more than once). The output must then open one more stream; it used to stay silent and call itself repaired.
// Run: run-aaudio-reopen-test.cmd (MSVC); the folder aaudio-stub stands in for the Android headers.
#define __ANDROID__ 1
#include <dlfcn.h>
#include <aaudio/AAudio.h>
#include "aaudio_audio_sink.cpp"

#include <cstdio>
#include <set>

static std::mutex g_lock;
static std::set<int> g_open;        // streams opened and not closed
static std::set<int> g_dead;        // streams the phone has ended
static std::set<int> g_endAtStart;  // the numbers of the streams the phone ends while they are being started
static int g_opened = 0;
static AAudioStream_errorCallback g_error = nullptr;
static void* g_user = nullptr;
// the phone that asks for 0 frames while a stream is closed, until the answer is "stop" (Android 9 does so without end)
static AAudioStream_dataCallback g_data = nullptr;
static void* g_dataUser = nullptr;
static int g_noStop = 0, g_closes = 0;   // closes in which "stop" never came; closes in all
static bool ask_nothing(AAudioStream* s) { int16_t none[2] = {0, 0}; return g_data && g_data(s, g_dataUser, none, 0) == AAUDIO_CALLBACK_RESULT_STOP; }

static void end_stream(AAudioStream* s)
{
    { std::lock_guard<std::mutex> g(g_lock); g_dead.insert(s->number); }
    std::thread([s]() { g_error(s, g_user, AAUDIO_ERROR_DISCONNECTED); }).join();   // Android calls from a thread of its own
}

static aaudio_result_t f_create(AAudioStreamBuilder** b) { static AAudioStreamBuilder one; *b = &one; return AAUDIO_OK; }
static void f_set_int(AAudioStreamBuilder*, int32_t) {}
static void f_set_data(AAudioStreamBuilder*, AAudioStream_dataCallback d, void* user) { g_data = d; g_dataUser = user; }
static void f_set_error(AAudioStreamBuilder*, AAudioStream_errorCallback e, void* user) { g_error = e; g_user = user; }
static aaudio_result_t f_open(AAudioStreamBuilder*, AAudioStream** s)
{
    std::lock_guard<std::mutex> g(g_lock);
    *s = new AAudioStream{++g_opened};   // kept for the whole run: a test program
    g_open.insert(g_opened);
    return AAUDIO_OK;
}
static aaudio_result_t f_delete(AAudioStreamBuilder*) { return AAUDIO_OK; }
static aaudio_result_t f_start(AAudioStream* s) { if (g_endAtStart.count(s->number)) end_stream(s); return AAUDIO_OK; }
static aaudio_result_t f_stop(AAudioStream*) { return AAUDIO_OK; }
static aaudio_result_t f_close(AAudioStream* s) { bool stop = false; for (int i = 0; i < 1000 && !stop; ++i) stop = ask_nothing(s); ++g_closes; if (!stop) ++g_noStop; std::lock_guard<std::mutex> g(g_lock); g_open.erase(s->number); return AAUDIO_OK; }
static int32_t f_set_size(AAudioStream*, int32_t n) { return n; }
static int32_t f_get(AAudioStream*) { return 256; }
static int32_t f_rate(AAudioStream*) { return 22050; }
static int32_t f_xruns(AAudioStream*) { return 0; }

void* dlopen(const char*, int) { static int lib; return &lib; }
void* dlsym(void*, const char* name)
{
    const std::string n = name;
#define FN(text, f) if (n == text) return reinterpret_cast<void*>(&f)
    FN("AAudio_createStreamBuilder", f_create);
    FN("AAudioStreamBuilder_setDataCallback", f_set_data);
    FN("AAudioStreamBuilder_setErrorCallback", f_set_error);
    FN("AAudioStreamBuilder_openStream", f_open);
    FN("AAudioStreamBuilder_delete", f_delete);
    FN("AAudioStream_requestStart", f_start);
    FN("AAudioStream_requestStop", f_stop);
    FN("AAudioStream_close", f_close);
    FN("AAudioStream_setBufferSizeInFrames", f_set_size);
    FN("AAudioStream_getBufferSizeInFrames", f_get);
    FN("AAudioStream_getFramesPerDataCallback", f_get);
    FN("AAudioStream_getXRunCount", f_xruns);
    FN("AAudioStream_getSampleRate", f_rate);
#undef FN
    if (n.compare(0, 23, "AAudioStreamBuilder_set") == 0) return reinterpret_cast<void*>(&f_set_int);
    return nullptr;
}

static int g_failures = 0;
static void check(bool ok, const char* what) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", what); if (!ok) ++g_failures; }

// One living stream and none left over; waits up to 5 s for the repair (a time limit, not a measurement).
static bool plays(midibn::android::AudioSink& sink)
{
    for (int i = 0; i < 500; ++i) {
        {
            std::lock_guard<std::mutex> g(g_lock);
            if (!sink.stream_lost() && g_open.size() == 1 && !g_dead.count(*g_open.begin())) return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::lock_guard<std::mutex> g(g_lock);
    std::printf("  streams opened %d, still open %d, the output calls itself lost: %s\n", g_opened, static_cast<int>(g_open.size()), sink.stream_lost() ? "yes" : "no");
    return false;
}

static void round_of(const char* what, bool endAfterwards, std::set<int> endAtStart)
{
    { std::lock_guard<std::mutex> g(g_lock); g_opened = 0; g_open.clear(); g_dead.clear(); }
    g_endAtStart = endAtStart;
    std::unique_ptr<midibn::android::AudioSink> sink = midibn::android::make_aaudio_audio_sink();
    std::string error;
    bool ok = sink->start(midibn::android::AudioConfig(), [](int16_t*, size_t) {}, error);
    if (ok && endAfterwards) {
        AAudioStream first{1};
        end_stream(&first);
    }
    ok = ok && plays(*sink);
    check(ok, what);
    if (ok) {
        AAudioStream live{*g_open.begin()};
        check(!ask_nothing(&live), "  a stream that plays goes on after a request for 0 frames");
    }
    sink->stop();
    check(g_open.empty(), "  stop leaves no stream open");
}

int main()
{
    round_of("an undisturbed start plays", false, {});
    round_of("one disconnect: a new stream plays", true, {});
    round_of("a second disconnect while the new stream starts: a third stream plays", true, {2});
    round_of("two more disconnects while the new streams start: a fourth stream plays", true, {2, 3});
    round_of("a disconnect while the first stream starts: a second stream plays", false, {1});
    std::printf("  %d closes, %d of them would never have ended\n", g_closes, g_noStop);
    check(g_closes > 5 && g_noStop == 0, "every close ends when the phone asks for 0 frames until it is told to stop");
    std::printf(g_failures ? "aaudio_reopen_test: %d FAILED\n" : "aaudio_reopen_test: all checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}

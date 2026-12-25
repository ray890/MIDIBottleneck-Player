// the finished player's own engine plays one section of a song into the real built-in synth (Sonivox or FM) in real time, with a
// pretend sound device: nothing is heard, no device is opened. It reports what became of the note starts, how late the sender was, the sound
// that was missing, and (by looking 500 times a second at where each thread is) where the time goes.
//   real_play SONG.mid FROM_S SECONDS sonivox|fm OUT.csv [voices=N] [auto=0|1] [keys=N] [late=MS] [relief=0|1] [skip=S] [profile=0|1] [when=0..4] [evbuf=N] [merge=0|1|2]
// merge (an experiment, not in the player): notes stacked on one key are played as one, until the last of them ends. 1 = started at the same
// tick, 2 = started within 5 ms of the one that is played. The loudness is not added up.
// skip: seconds at the start left out of the sums and the profile. SONG "known": 100 pairs of equal notes a second, 0.5 s each, for the trial.
// Exit code 0 = measured, 2 = could not run (RESULT: ERROR).
#include "xsong.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <unordered_map>
#include <dbghelp.h>
#include <tlhelp32.h>
#include "midibn/engine/playback_engine.h"
#include "midibn/midi_loader.h"
#include "win32_platform.h"
#include "win32_timing.h"
#define private public   // only its count of note starts is read
#include "sonivox_synth.h"
#undef private
#include "sonivox_win_output.h"
#include "fm_win_output.h"
using namespace midibn;
using namespace midibn::synths;

static double now_s() { static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }(); LARGE_INTEGER t; QueryPerformanceCounter(&t); return double(t.QuadPart) / double(f.QuadPart); }

struct Device { std::atomic<double> gap_s{0}; std::atomic<int> gaps{0}; std::atomic<uint64_t> frames{0}; std::atomic<int> rate{0}, buffer{0}; std::atomic<double> square{0}; };
class PretendDevice : public WasapiStream {   // takes sound at the speed of a real device, 10 ms at a time
public:
    explicit PretendDevice(std::shared_ptr<Device> d) : d_(std::move(d)) {}
    bool open(int rate, bool is_float, int ahead_ms, Opened& o, std::string&, std::string&) override
    {
        rate_ = rate; float_ = is_float; size_ = static_cast<uint32_t>(int64_t(rate) * std::max(20, 2 * ahead_ms) / 1000);
        o.device = "Pretend device"; o.buffer_frames = size_; o.period_us = 10000; buf_.assign(size_t(size_) * (is_float ? 8 : 4), 0); d_->rate = rate; d_->buffer = static_cast<int>(size_); return true;
    }
    bool wait(uint32_t) override { const double p = 0.010; next_ += p; double t = now_s(); if (next_ < t - p) next_ = t; while ((t = now_s()) < next_) Sleep(1); return true; }
    long padding(uint32_t& frames) override { frames = held(); return S_OK; }
    long get_buffer(uint32_t, uint8_t*& data) override { data = buf_.data(); return S_OK; }
    long release_buffer(uint32_t frames) override
    {
        held(); double q = 0;
        if (float_) { const float* p = reinterpret_cast<const float*>(buf_.data()); for (uint32_t i = 0; i < frames * 2; ++i) q += double(p[i]) * p[i]; }
        else { const int16_t* p = reinterpret_cast<const int16_t*>(buf_.data()); for (uint32_t i = 0; i < frames * 2; ++i) q += double(p[i]) * p[i] / 1073741824.0; }
        d_->square = d_->square + q / 2; d_->frames += frames; written_ += frames; return S_OK;
    }
    long start() override { t0_ = next_ = now_s(); running_ = true; return S_OK; }
    void stop() override { running_ = false; }
private:
    uint32_t held()
    {
        if (!running_) return static_cast<uint32_t>(written_);
        const double played = (now_s() - t0_) * rate_;
        if (played > written_) { d_->gap_s = d_->gap_s + (played - written_) / rate_; ++d_->gaps; written_ = played; }
        return static_cast<uint32_t>(std::min<double>(size_, written_ - played));
    }
    std::shared_ptr<Device> d_; std::vector<uint8_t> buf_; int rate_ = 0; bool float_ = false, running_ = false; uint32_t size_ = 0; double t0_ = 0, next_ = 0, written_ = 0;
};

class InMemory : public platform::ByteSource { public: std::vector<uint8_t> b; int64_t size() const override { return int64_t(b.size()); }
    size_t read_at(int64_t o, uint8_t* to, size_t n) override { if (o < 0 || size_t(o) >= b.size()) return 0; n = std::min(n, b.size() - size_t(o)); std::memcpy(to, b.data() + o, n); return n; } };
static void to_song(const std::vector<Ev>& v, std::vector<uint8_t>& b)   // one track in memory, one tick = 50 us
{
    b.reserve(v.size() * 4 + 64);
    for (uint8_t x : {77, 84, 104, 100, 0, 0, 0, 6, 0, 0, 0, 1, 10000 >> 8, 10000 & 255, 77, 84, 114, 107, 0, 0, 0, 0}) b.push_back(x);
    uint32_t last = 0; uint8_t run = 0;
    for (const Ev& e : v) {
        const uint32_t t = std::max(last, static_cast<uint32_t>(e.us / 50 + 0.5)); uint32_t d = t - last; last = t;
        if (d >= 1u << 21) b.push_back(uint8_t(d >> 21 | 128)); if (d >= 1u << 14) b.push_back(uint8_t(d >> 14 | 128)); if (d >= 128) b.push_back(uint8_t(d >> 7 | 128)); b.push_back(d & 127);
        if (e.m[0] != run) b.push_back(run = e.m[0]); b.push_back(e.m[1]); if (e.n == 3) b.push_back(e.m[2]);
    }
    for (uint8_t x : {0, 255, 47, 0}) b.push_back(x);
    const uint32_t n = static_cast<uint32_t>(b.size() - 22); for (int i = 0; i < 4; ++i) b[18 + i] = uint8_t(n >> (24 - 8 * i));
}

struct Looker {   // where each thread is, 500 times a second
    std::atomic<bool> on{false}, end{false}; std::unordered_map<uint32_t, std::unordered_map<uint64_t, uint32_t>> at; std::vector<uint32_t> skip; uint64_t looks = 0; std::thread t;
    void start() { t = std::thread([this] {
        skip.push_back(GetCurrentThreadId()); std::map<uint32_t, HANDLE> th; double scan = 0; uint32_t seed = 2463534242u; HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS); if (!timer) { std::printf("RESULT: ERROR no timer\n"); std::_Exit(2); }
        while (!end) {
            // at random moments, 1 to 3 ms apart: looks in step with the timer tick would fall on the device's own wake-ups (found in the trial)
            seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; LARGE_INTEGER due; due.QuadPart = -int64_t(10000 + seed % 20000);
            SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 50); if (!on) continue;
            if (now_s() > scan) { scan = now_s() + 0.25; HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 e; e.dwSize = sizeof e;
                for (BOOL k = Thread32First(s, &e); k; k = Thread32Next(s, &e)) if (e.th32OwnerProcessID == GetCurrentProcessId() && !th.count(e.th32ThreadID) && std::find(skip.begin(), skip.end(), e.th32ThreadID) == skip.end())
                    th[e.th32ThreadID] = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID);
                CloseHandle(s); }
            ++looks;
            for (auto& x : th) { if (!x.second || SuspendThread(x.second) == DWORD(-1)) continue; CONTEXT c; c.ContextFlags = CONTEXT_CONTROL; const BOOL ok = GetThreadContext(x.second, &c); ResumeThread(x.second); if (ok) ++at[x.first][c.Rip]; }
        }
        for (auto& x : th) if (x.second) CloseHandle(x.second); CloseHandle(timer); }); }
    void report()
    {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES); if (!SymInitialize(GetCurrentProcess(), nullptr, TRUE)) { std::printf("profile: no symbols\n"); return; }
        for (auto& th : at) {
            std::unordered_map<std::string, uint32_t> f; uint32_t all = 0, idle = 0;
            for (auto& x : th.second) { char room[sizeof(SYMBOL_INFO) + 400]; SYMBOL_INFO* s = reinterpret_cast<SYMBOL_INFO*>(room); s->SizeOfStruct = sizeof(SYMBOL_INFO); s->MaxNameLen = 300; DWORD64 off = 0;
                const std::string n = SymFromAddr(GetCurrentProcess(), x.first, &off, s) ? s->Name : "?"; all += x.second; if (n.find("Nt") == 0 || n.find("Zw") == 0) idle += x.second; else f[n] += x.second; }
            if (all - idle < looks / 100) continue;
            std::printf("thread %u: busy %.1f %% of the time\n", th.first, 100.0 * (all - idle) / looks);
            std::vector<std::pair<uint32_t, std::string>> l; for (auto& x : f) l.push_back({x.second, x.first}); std::sort(l.rbegin(), l.rend());
            for (size_t i = 0; i < l.size() && i < 60 && l[i].first * 1000 >= all - idle; ++i) std::printf("   %5.1f %%  %s\n", 100.0 * l[i].first / (all - idle), l[i].second.substr(0, 110).c_str());
        }
    }
};

struct Now { uint64_t started = 0, stolen = 0, refused = 0, shed = 0, dropped = 0, evbuf = 0, queue = 0, late = 0, lowered = 0, waiting = 0; unsigned voices = 0, limit = 0; double render_s = 0, drain_s = 0, mix_s = 0, late_ms = 0; };
int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 4096);
    if (argc < 6) { std::printf("RESULT: ERROR usage: real_play SONG.mid FROM_S SECONDS sonivox|fm OUT.csv [name=value ...]\n"); return 2; }
    const double from = std::atof(argv[2]), len = std::atof(argv[3]); const bool sv = !std::strcmp(argv[4], "sonivox");
    if (!sv && std::strcmp(argv[4], "fm")) { std::printf("RESULT: ERROR sonivox or fm\n"); return 2; }
    int voices = 0, autov = -1, keys = -1, late = -1, relief = -1, profile = 1, when = -1, evbuf = 0, merge = 0; double skip = 0;
    for (int i = 6; i < argc; ++i) { const std::string a = argv[i]; const size_t q = a.find('='); const std::string k = a.substr(0, q); const double v = q == a.npos ? 0 : std::atof(a.c_str() + q + 1);
        if (k == "voices") voices = int(v); else if (k == "auto") autov = int(v); else if (k == "keys") keys = int(v); else if (k == "late") late = int(v); else if (k == "relief") relief = int(v); else if (k == "skip") skip = v;
        else if (k == "profile") profile = int(v); else if (k == "when") when = int(v); else if (k == "evbuf") evbuf = int(v); else if (k == "merge") merge = int(v); else { std::printf("RESULT: ERROR unknown %s\n", a.c_str()); return 2; } }
    std::vector<Ev> v;
    if (!std::strcmp(argv[1], "known")) for (int i = 0; i < int(len * 100); ++i) for (int twice = 0; twice < 2; ++twice) { v.push_back({i * 1e4, uint32_t(i), {0x90, uint8_t(30 + i % 60), 90}, 3}); if (i >= 50) v.push_back({i * 1e4, uint32_t(i), {0x80, uint8_t(30 + (i - 50) % 60), 0}, 3}); }
    else { XSong s; if (!s.open(argv[1])) { std::printf("RESULT: ERROR %s\n", s.error.c_str()); return 2; } s.section(from, from + len, v); }
    if (merge) {
        struct Key { double at = -1e9; uint32_t tick = UINT32_MAX, extra = 0; }; std::vector<Key> key(2048); const size_t before = v.size(); size_t o = 0; const double t = now_s();
        for (const Ev& e : v) { const int k = e.m[0] >> 4;
            if (k == 8 || k == 9) { Key& x = key[size_t(e.m[0] & 15) * 128 + (e.m[1] & 127)];
                if (k == 9 && e.m[2]) { if (merge == 1 ? x.tick == e.tick && x.at == e.us : e.us - x.at < 5000) { ++x.extra; continue; } x.tick = e.tick; x.at = e.us; }
                else if (x.extra) { --x.extra; continue; } }
            v[o++] = e; }
        const double d = now_s() - t; v.resize(o); std::printf("merged: %zu of %zu messages left (%.1f %%), %.1f ns a message\n", o, before, 100.0 * o / before, d * 1e9 / before); }
    if (v.empty()) { std::printf("RESULT: ERROR no messages there\n"); return 2; }
    std::vector<uint64_t> asked(size_t(len * 10) + 2), all(asked.size()); uint64_t scored = 0, scored_all = 0;
    for (const Ev& e : v) { const size_t i = std::min(asked.size() - 1, size_t(e.us / 1e5)); ++all[i]; if (e.us >= skip * 1e6) ++scored_all; if ((e.m[0] >> 4) == 9 && e.m[2]) { ++asked[i]; if (e.us >= skip * 1e6) ++scored; } }
    auto song = std::make_shared<Song>(); std::shared_ptr<engine::PlaybackSong> play;
    { InMemory m; to_song(v, m.b); const size_t count = v.size(); std::vector<Ev>().swap(v); LoadError e; if (!load_song(m, LoadOptions(), *song, e)) { std::printf("RESULT: ERROR load: %s\n", e.message.c_str()); return 2; }
      play = engine::make_playback_song(*song, "section", song); if (play->events.count() < int64_t(count)) { std::printf("RESULT: ERROR %lld of %zu messages loaded\n", (long long)play->events.count(), count); return 2; } }

    auto dev = std::make_shared<Device>(); std::shared_ptr<SonivoxWinOutput> so; std::shared_ptr<FmWinOutput> fo; std::shared_ptr<platform::MidiOutput> out;
    if (sv) { so = std::make_shared<SonivoxWinOutput>(); out = so; so->sink_for_tests().set_stream_factory([dev] { return std::unique_ptr<WasapiStream>(new PretendDevice(dev)); });
        auto& c = so->settings(); if (voices) c.set_voice_limit(voices); if (autov >= 0) c.set_auto_voices(autov != 0); if (keys >= 0) c.set_same_key_limit(keys); if (relief >= 0) c.set_overload_relief_on(relief != 0);
        if (late >= 0) c.set_late_drop_ms(late); if (when >= 0 || evbuf) { auto b = so->event_buffer(); if (evbuf) b.size = evbuf; if (when >= 0) b.when_full = static_cast<output::WhenFull>(when); so->set_event_buffer(b); }
        std::printf("event buffer %u messages, when full %d\n", unsigned(so->event_buffer().size), int(so->event_buffer().when_full)); }
    else { fo = std::make_shared<FmWinOutput>(); out = fo; fo->sink_for_tests().set_stream_factory([dev] { return std::unique_ptr<WasapiStream>(new PretendDevice(dev)); });
        if (voices) fo->put_setting(0x0400, voices); if (autov >= 0) fo->put_setting(0x0401, autov); if (late >= 0) fo->set_late_ms(late); }
    if (!out->open(0).ok()) { std::printf("RESULT: ERROR the synth did not open\n"); return 2; }
    auto read = [&] { Now n;
        if (sv) { const auto l = so->live(); const auto& s = l.s; n.stolen = s.notes_stolen; n.refused = s.notes_dropped; n.shed = s.voices_shed; n.dropped = l.dropped; n.evbuf = l.dropped_evbuf; n.queue = l.dropped_queue; n.late = s.late_events; n.lowered = s.auto_voice_lowered;
            n.started = so->synth().rw_applied_.load(); n.voices = s.voices; n.limit = s.voice_limit; n.render_s = s.render_us / 1e6; n.drain_s = s.drain_us / 1e6; n.mix_s = s.eas_us / 1e6; n.late_ms = s.late_now_us / 1000.0; n.waiting = uint64_t(l.queue_fill_percent * l.queue_size / 100); }
        else { FmCore::EngineCounts c; fo->engine_counts(c); const auto b = fo->brief_reading(GetTickCount(), 0); const auto a = fo->auto_voice_reading(); n.started = (c.played + 1) / 2; n.refused = c.refused; n.late = fo->late_skipped(); n.dropped = fo->messages_dropped(); n.stolen = 0; n.lowered = a.lowered;
            n.voices = c.voices; n.limit = b.limit; n.waiting = b.queued; n.render_s = b.busy_pct / 100.0; }
        return n; };
    Sleep(300);
    std::FILE* f = std::fopen(argv[5], "w"); if (!f) { std::printf("RESULT: ERROR cannot write %s\n", argv[5]); return 2; }
    std::fprintf(f, "s,asked,messages,sent,sender_late_ms,voices,limit,dropped,evbuf,queue,refused,stolen,shed,started,waiting,synth_late_ms,busy_pct,gap_ms,level_db\n");
    Looker look; if (profile) { look.skip.push_back(GetCurrentThreadId()); look.start(); }
    auto services = std::make_shared<win32::Win32EngineServices>(); int rc = 0; Now a = read(), base = a; double worst_send = 0, worst_synth = 0, vs = 0, busy_sum = 0; int nv = 0, lowest = 1 << 30; double gap0 = 0, gapw = dev->gap_s, sq = dev->square; uint64_t fr = dev->frames; int gaps0 = 0; int64_t sent0 = 0, sentw = 0;
    {
        engine::PlaybackEngine e(services); e.set_simulate_slowdown(false);
        const auto err = e.start(play, out, engine::ProcessingMode::Queue, 0, false);
        if (!err.ok()) { std::printf("RESULT: ERROR the engine did not start\n"); return 2; }
        const double t0 = now_s(); bool scoring = false; size_t i = 0;
        for (; now_s() - t0 < len + 0.5; ++i) {
            const double until = t0 + (i + 1) * 0.1; while (now_s() < until) Sleep(1);
            const double at = (i + 1) * 0.1; const auto snap = e.snapshot(); const Now n = read(); const double g = dev->gap_s, q = dev->square; const uint64_t fn = dev->frames;
            const double lvl = fn > fr && q > sq ? 10 * std::log10((q - sq) / double(fn - fr)) : -120;
            const double busy = sv ? (n.render_s - a.render_s) / 0.1 * 100 : n.render_s * 100;
            const double behind = snap.current_lag_microseconds / 1000.0;
            std::fprintf(f, "%.1f,%llu,%llu,%lld,%.1f,%u,%u,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.1f,%.0f,%.1f,%.1f\n", from + at, i < asked.size() ? asked[i] : 0, i < all.size() ? all[i] : 0, (long long)(snap.processed_events - sentw), behind, n.voices, n.limit, n.dropped - a.dropped, n.evbuf - a.evbuf, n.queue - a.queue, n.refused - a.refused,
                n.stolen - a.stolen, n.shed - a.shed, n.started - a.started, n.waiting, n.late_ms, busy, (g - gapw) * 1000, lvl);
            if (scoring && at <= len + 0.01) { worst_send = std::max(worst_send, behind); worst_synth = std::max(worst_synth, n.late_ms); vs += n.voices; ++nv; lowest = std::min(lowest, int(n.limit)); busy_sum += busy; }
            if (!scoring && at >= skip - 0.001) { scoring = true; look.on = true; base = n; gap0 = g; gaps0 = dev->gaps; sent0 = snap.processed_events; }
            if (at >= len - 0.001) look.on = false;
            a = n; gapw = g; sq = q; fr = fn; sentw = snap.processed_events;
        }
        const auto snap = e.snapshot(); const Now n = read(); const double d = std::max(0.1, len - skip);
        std::printf("asked for %llu note starts (%.0f a second), %llu messages; the engine sent %lld, still %lld to send at the end\n", scored, scored / d, scored_all, (long long)(snap.processed_events - sent0), (long long)(play->events.count() - snap.processed_events));
        std::printf("messages dropped %llu (event buffer %llu, queue %llu), note starts refused %llu, took a sounding voice %llu, release tails cut %llu, note starts that reached the synth %s%llu, late %llu, limit lowered %llu times, lowest %d\n", n.dropped - base.dropped, n.evbuf - base.evbuf, n.queue - base.queue, n.refused - base.refused, n.stolen - base.stolen, n.shed - base.shed, sv ? "" : "about (half its messages) ", n.started - base.started, n.late - base.late, n.lowered - base.lowered, lowest);
        std::printf("sender behind at most %.0f ms, synth late at most %.0f ms; voices sounding %.0f on average; sound thread busy %.0f %% (hand-over %.0f %%, mixing %.0f %%); missing sound %.0f ms in %d gaps\n", worst_send, worst_synth, nv ? vs / nv : 0, nv ? busy_sum / nv : 0, (n.drain_s - base.drain_s) / d * 100, (n.mix_s - base.mix_s) / d * 100, (dev->gap_s - gap0) * 1000, dev->gaps - gaps0);
        e.stop();
    }
    look.end = true; if (look.t.joinable()) look.t.join();
    std::fclose(f); out->close(); if (profile) look.report();
    std::printf("device: %d Hz, buffer %d frames\nRESULT: MEASURED\n", dev->rate.load(), dev->buffer.load());
    return rc;
}

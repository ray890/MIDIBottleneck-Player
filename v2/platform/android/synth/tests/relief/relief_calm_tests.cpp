// (project decision of 12-24):
// the overload relief ("Keep up under heavy load") must leave the notes alone while the sound is safely in time, and must still act at
// once in a real overload. The real Sonivox synth on a made-up clock (as held_back_tests.cpp, whose song reader is used); nothing is played.
//   midibn-relief-calm-tests                                       the checks (made-up passages)
//   midibn-relief-calm-tests SONG.mid FROM TO VOICE_NS MESSAGE_NS RELIEF AUTO HEADROOM LATE_MS RESERVE_MS
//        replays a song's section, read in place. RELIEF, AUTO: 0 or 1. HEADROOM: 0 = the processor's clock is fixed; 125 to 200 = it
//        follows the load as Android does and keeps the busy share near 100 / HEADROOM. RESERVE_MS: what the sound output holds.
//   midibn-relief-calm-tests cost SONG.mid FROM TO                 the engine's own mixing time per voice on this PC, per second
// Exit code 0 = passed or measured, 1 = a check failed, 2 = could not run (RESULT: ERROR).
#define main held_back_main
#include "held_back_tests.cpp"
#undef main
#include <chrono>

struct Load { double voice_ns = 2500, message_ns = 150; bool relief = true, autov = false, keep = true; double headroom = 0; int late_ms = 0; double reserve_ms = 40; };
struct Quarter { double load = 0, voices = 0, clock = 0; int n = 0, at_most = 0, cap = 1 << 30; uint64_t shed = 0, needless = 0, stolen = 0, dropped = 0; double late = 0, reserve = 1e9; int active = 0; };
struct Result {
    std::vector<Quarter> q;
    uint64_t shed = 0, needless = 0, stolen = 0, dropped = 0; double worst = 0, p95 = 0, median = 0, missing_ms = 0, reserve = 1e9; int gaps = 0, lowered = 0;
    double first_shed_s = -1, first_behind_s = -1; uint64_t sum = 1469598103934665603ull;
};

static Result run(const std::vector<Ev>& ev, const Load& u, double tail_s = 0)
{
    Result o;
    SonivoxSynth s;
    double clock_us = 1000000, speed = 1, util = 0;   // speed: the processor's clock, 1 = full
    int64_t work_ns = 0;
    uint64_t bytes_done = 0; double msg_done = 0;
    std::vector<int32_t> late;
    s.set_time_source([&] { return static_cast<uint64_t>(clock_us); });
    auto clock = [&] { const uint64_t b = s.bytes_rendered_.load(); if (b < bytes_done) bytes_done = b; msg_done += static_cast<double>(b - bytes_done) / 3 * u.message_ns / speed; bytes_done = b; return work_ns + static_cast<int64_t>(msg_done); };
    s.set_handover_clock_for_test(clock);
    s.set_call_time_from_handover_clock_for_test(true);
    s.set_mix_cost_for_test([&] { work_ns += static_cast<int64_t>((200000 + u.voice_ns * s.lib_->StreamActiveVoices(static_cast<EAS_HANDLE>(s.stream_))) / speed); });
    s.set_late_tap_for_test(&late);
    s.set_timed_events(true);
    s.set_overload_governor(true);
    auto& c = s.settings();
    c.set_evbuf_intake(1); c.set_evbuf_size(20000); c.set_evbuf_when_full(static_cast<int>(midibn::output::WhenFull::DropOldest)); c.set_queue_messages(6000);
    c.set_keep_block_on_time(u.keep); c.set_overload_relief_on(u.relief); c.set_voice_limit(65535); c.set_auto_voices(u.autov);
    c.late_drop_ms.store(u.late_ms); c.set_mono(0); c.set_rate16k(0);
    std::string error;
    if (!s.init(error)) { std::printf("RESULT: ERROR the synth did not start: %s\n", error.c_str()); std::exit(2); }
    const int frames = s.block_;
    const double period = frames * 1e6 / s.rate_, start = clock_us, end = (ev.empty() ? 0 : ev.back().us) + tail_s * 1e6;
    std::vector<int16_t> buf(static_cast<size_t>(frames) * 2);
    size_t next = 0, late_at = 0;
    double free_at = start, lost = 0;   // lost: sound missing so far moves every later deadline
    s.render(buf.data(), frames);
    int cap = s.applied_voices_;
    for (int64_t i = 1; (i - 1) * period < end; ++i) {
        const double due = start + i * period + lost, at = std::max(due, free_at);
        for (; next < ev.size() && start + ev[next].us <= at; ++next) { clock_us = std::max(start + ev[next].us, clock_us); s.push(ev[next].m, ev[next].n); }
        clock_us = at;
        work_ns += static_cast<int64_t>(at * 1000) - clock();
        const uint64_t shed0 = s.voices_shed_.load(), stolen0 = s.notes_stolen_.load(), drop0 = s.queue_dropped_total();
        s.render(buf.data(), frames);
        const double busy = static_cast<double>(clock()) / 1000 - at, load = busy / period;
        free_at = at + busy;
        const double behind = std::max(0.0, free_at - (due + period));   // of the output's reserve, after this block
        double reserve = u.reserve_ms - behind / 1000;
        if (reserve < 0) { ++o.gaps; o.missing_ms -= reserve; lost -= reserve * 1000; reserve = 0; }
        const double t = (at - start) / 1e6;
        const uint64_t shed = s.voices_shed_.load() - shed0;
        const bool waiting = s.overdue_.load() > 0;
        const size_t qn = static_cast<size_t>(t * 4);
        if (o.q.size() <= qn) o.q.resize(qn + 1);
        Quarter& q = o.q[qn];
        const int voices = static_cast<int>(s.voices_.load()), now_cap = u.autov ? s.auto_cap_.cap() : 65535;
        ++q.n; q.load += load; q.voices += voices; q.clock += speed; q.at_most = std::max(q.at_most, voices); q.cap = std::min(q.cap, now_cap); q.reserve = std::min(q.reserve, reserve);
        q.shed += shed; if (shed && behind <= 0 && !waiting) { q.needless += shed; o.needless += shed; }
        q.stolen += s.notes_stolen_.load() - stolen0; q.dropped += s.queue_dropped_total() - drop0; q.active += s.governor_active_ ? 1 : 0;
        for (; late_at < late.size(); ++late_at) q.late = std::max(q.late, late[late_at] / 1000.0);
        if (now_cap < cap) ++o.lowered;
        cap = now_cap;
        if (shed && o.first_shed_s < 0) o.first_shed_s = t;
        if ((behind > 0 || waiting) && o.first_behind_s < 0) o.first_behind_s = t;
        o.reserve = std::min(o.reserve, reserve);
        for (int16_t x : buf) o.sum = (o.sum ^ static_cast<uint16_t>(x)) * 1099511628211ull;
        if (u.headroom > 0) {   // Android's schedutil: the work done in the last ~32 ms (at full clock) times a headroom gives the clock
            const double decay = std::pow(0.5, std::max(busy, period) / 32000.0);
            util = util * decay + std::min(1.0, load * speed) * (1 - decay);
            clock();   // the messages so far at the old clock
            speed = std::min(1.0, std::max(0.25, util * u.headroom / 100));
        }
    }
    o.shed = s.voices_shed_.load(); o.stolen = s.notes_stolen_.load(); o.dropped = s.queue_dropped_total();
    std::sort(late.begin(), late.end());
    if (!late.empty()) { o.worst = late.back() / 1000.0; o.median = late[late.size() / 2] / 1000.0; o.p95 = late[late.size() * 95 / 100] / 1000.0; }
    s.shutdown();
    return o;
}

static void line(const char* what, const Result& r)
{
    std::printf("  %-26s shed %6llu, of them %6llu while in time; stolen %6llu, not played %7llu; late: worst %6.1f, 95 %% under %6.1f, middle %5.1f ms; missing %5.0f ms in %d gaps, reserve at least %.1f; limit lowered %d; sum %016llx\n", what,
        static_cast<unsigned long long>(r.shed), static_cast<unsigned long long>(r.needless), static_cast<unsigned long long>(r.stolen), static_cast<unsigned long long>(r.dropped), r.worst, r.p95, r.median, r.missing_ms, r.gaps, r.reserve, r.lowered, static_cast<unsigned long long>(r.sum));
}

static int cost(const char* path, double from, double to)
{
    std::vector<Ev> ev;
    if (!section(path, from, to, ev)) { std::printf("RESULT: ERROR no such song or no events there\n"); return 2; }
    SonivoxSynth s; double clock_us = 1000000;
    s.set_time_source([&] { return static_cast<uint64_t>(clock_us); }); s.set_timed_events(true); s.set_handover_time_limit(false);
    auto& c = s.settings(); c.set_evbuf_intake(1); c.set_evbuf_size(2000000); c.set_queue_messages(1000000); c.set_voice_limit(65535); c.set_mono(0); c.set_rate16k(0); c.set_auto_voices(false); c.set_keep_block_on_time(false);
    std::string error; if (!s.init(error)) { std::printf("RESULT: ERROR %s\n", error.c_str()); return 2; }
    const double period = s.block_ * 1e6 / s.rate_, start = clock_us; std::vector<int16_t> buf(static_cast<size_t>(s.block_) * 2);
    static std::vector<ReliefVoice> rv(65535);
    size_t next = 0; std::vector<double> per; int sec = 0; double sumv = 0; int n = 0, places = 0, muting = 0, release = 0;
    s.render(buf.data(), s.block_);
    for (int64_t i = 1; (i - 1) * period < ev.back().us; ++i) {
        const double at = start + i * period, t = (at - start) / 1e6;
        if (static_cast<int>(t) != sec && !per.empty()) {
            std::sort(per.begin(), per.end());
            std::printf("  second %5.0f: %6.0f voices on average (%d places in the table, %d fading out, %d ending at the end); a block's whole call per voice: quickest tenth %5.0f ns, middle %5.0f ns\n", from + sec, sumv / n, places, release, muting, per[per.size() / 10], per[per.size() / 2]);
            sec = static_cast<int>(t); per.clear(); sumv = 0; n = 0;
        }
        for (; next < ev.size() && start + ev[next].us <= at; ++next) { clock_us = std::max(start + ev[next].us, clock_us); s.push(ev[next].m, ev[next].n); }
        clock_us = at;
        const auto a = std::chrono::steady_clock::now(); s.render(buf.data(), s.block_); const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - a).count();
        const double v = s.voices_.load(); if (v > 0) per.push_back(ns / v); sumv += v; ++n;
        if ((i & 31) == 0) { places = relief_voices(s.eas_, rv.data(), 65535); muting = release = 0; for (int k = 0; k < places; ++k) { muting += rv[k].state == RV_MUTING; release += rv[k].state == RV_RELEASE; } }
    }
    s.shutdown();
    std::printf("RESULT: MEASURED\n");
    return 0;
}

// Notes of 0.1 s, "rate" a second for each stretch of time.
struct Stretch { double seconds, rate; };
static std::vector<Ev> stream(const std::vector<Stretch>& parts)
{
    std::vector<Ev> v; int k = 0; double from = 0;
    for (const Stretch& p : parts) {
        for (double t = from; t < from + p.seconds; t += 1 / p.rate, ++k) {
            const uint8_t ch = static_cast<uint8_t>((k / 88) % 9), note = static_cast<uint8_t>(20 + (k * 37) % 88);
            v.push_back({t * 1e6, {static_cast<uint8_t>(0x90 | ch), note, 90}, 3});
            v.push_back({(t + 0.1) * 1e6, {static_cast<uint8_t>(0x80 | ch), note, 0}, 3});
        }
        from += p.seconds;
    }
    std::stable_sort(v.begin(), v.end(), [](const Ev& a, const Ev& b) { return a.us < b.us; });
    return v;
}
static uint64_t shed_from(const Result& r, double s) { uint64_t n = 0; for (size_t i = static_cast<size_t>(s * 4); i < r.q.size(); ++i) n += r.q[i].shed; return n; }

static int checks()
{
    const double steady = 1500, full = 128 * 1e9 / 22050;
    // What a voice may cost for the steady stream to take 70 % of the time: from the voices it really has.
    Load u; u.relief = false; u.voice_ns = 1;
    const Result plain = run(stream({{4, steady}}), u);
    const Quarter& q = plain.q[12]; const double voices = q.voices / q.n, base = (0.70 * full - 200000) / voices;
    std::printf("the steady stream has %.0f voices; one may cost %.0f ns a block\n", voices, base);
    CHECK(voices > 200);
    for (double more : {1.0, 1.15}) {   // the load of the steady stream: about 70 %, then about 80 %
        u.voice_ns = base * more;
        std::printf("a short burst, then a stream that fits%s\n", more > 1 ? ", every voice 15 % dearer" : "");
        std::vector<Ev> ev = stream({{1, steady}, {0.3, steady * 8}, {4, steady}});
        for (bool autov : {false, true}) {
            u.autov = autov; u.relief = false; const Result off = run(ev, u); u.relief = true; const Result on = run(ev, u);
            line(autov ? "limit on, relief off" : "relief off", off); line(autov ? "limit on, relief on" : "relief on", on);
            CHECK(shed_from(on, 2.5) == 0);                                          // 1.2 s after the burst
            CHECK(on.missing_ms <= off.missing_ms + 0.01 && on.worst <= off.worst + 6);
        }
        u.autov = false;
        for (double headroom : {125.0, 143.0}) {   // the clock follows the load: the share of the time stays high whatever sounds
            std::printf("a steady stream while the clock follows the load (share kept near %.0f %%)%s\n", 10000 / headroom, more > 1 ? ", every voice 15 % dearer" : "");
            u.voice_ns = base * more; u.headroom = headroom; ev = stream({{5, steady}});
            u.relief = false; const Result off = run(ev, u); u.relief = true; const Result on = run(ev, u);
            line("relief off", off); line("relief on", on);
            CHECK(off.missing_ms == 0 && off.worst < 25);                            // it fits: else it proves nothing
            CHECK(on.shed * 50 <= static_cast<uint64_t>(steady * 5) && shed_from(on, 1) == 0);   // at most a moment at the start, while the clock rises
            CHECK(on.missing_ms == 0 && on.worst <= off.worst + 1);
        }
        u.headroom = 0;
        for (bool keep : {true, false}) {
            std::printf("a real overload for 2 s, %s%s\n", keep ? "each block kept on time" : "blocks not kept on time", more > 1 ? ", every voice 15 % dearer" : "");
            u.voice_ns = base * more; u.keep = keep; ev = stream({{1, steady}, {2, steady * 3}, {2, steady}});
            u.relief = false; const Result off = run(ev, u); u.relief = true; const Result on = run(ev, u);
            line("relief off", off); line("relief on", on);
            CHECK(off.missing_ms > 0);                                               // else it is no overload
            CHECK(on.shed > 500 && (on.first_behind_s < 0 || on.first_shed_s <= on.first_behind_s + 0.05));     // at once
            CHECK(on.missing_ms * 2 <= off.missing_ms && on.worst <= off.worst + 6);
            CHECK(shed_from(on, 4) == 0);                                            // 1 s after it
        }
        u.keep = true;
    }
    std::printf("RESULT: %s (%d checks, %d failed)\n", g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 4096);
    if (argc == 5 && !std::strcmp(argv[1], "cost")) return cost(argv[2], std::atof(argv[3]), std::atof(argv[4]));
    if (argc == 1) return checks();
    if (argc != 11) { std::printf("RESULT: ERROR usage: see the head of relief_calm_tests.cpp\n"); return 2; }
    std::vector<Ev> ev; const double from = std::atof(argv[2]);
    if (!section(argv[1], from, std::atof(argv[3]), ev)) { std::printf("RESULT: ERROR no such song or no events there\n"); return 2; }
    Load u; u.voice_ns = std::atof(argv[4]); u.message_ns = std::atof(argv[5]); u.relief = std::atoi(argv[6]) != 0; u.autov = std::atoi(argv[7]) != 0; u.headroom = std::atof(argv[8]); u.late_ms = std::atoi(argv[9]); u.reserve_ms = std::atof(argv[10]);
    const Result r = run(ev, u);
    line("whole section", r);
    for (size_t i = 0; i < r.q.size(); ++i) { const Quarter& q = r.q[i]; if (!q.n) continue;
        std::printf("  %7.2f s: load %4.0f %%, clock %3.0f %%, voices %5.0f (most %5d), limit %5d, relief on in %2d of %2d, shed %5llu (in time %5llu), stolen %5llu, not played %6llu, late %6.1f, reserve %5.1f\n", from + i / 4.0, 100 * q.load / q.n, 100 * q.clock / q.n, q.voices / q.n, q.at_most, q.cap, q.active, q.n,
            static_cast<unsigned long long>(q.shed), static_cast<unsigned long long>(q.needless), static_cast<unsigned long long>(q.stolen), static_cast<unsigned long long>(q.dropped), q.late, q.reserve); }
    std::printf("RESULT: MEASURED\n");
    return 0;
}

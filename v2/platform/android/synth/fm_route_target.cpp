// "Built-in synth (FM)" route target, see the header.
#include "fm_route_target.h"
#include "sonivox_route_target.h"   // gap_from_slow_block: the one rule for "slow block" against "output ran dry"
#include "fmsynth.h"
#include "midibn/app/live_input.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>
#include <time.h>

namespace midibn {
namespace android {

const char* const kFmDeviceName = "Built-in synth (FM)";

namespace {
std::mutex g_open_lock;
FmRouteTarget* g_open = nullptr;

int64_t steady_ns()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

size_t message_bytes(uint8_t status)   // 0 = System Exclusive (F0, collected to F7)
{
    if (status < 0xF0) { const uint8_t k = status & 0xF0; return (k == 0xC0 || k == 0xD0) ? 2 : 3; }
    switch (status) {
    case 0xF0: return 0;
    case 0xF1: case 0xF3: return 2;
    case 0xF2: return 3;
    default: return 1;
    }
}

std::string count_text(uint64_t n)   // 1,234,567
{
    std::string s = std::to_string(n), r;
    for (size_t i = 0; i < s.size(); ++i) { if (i && (s.size() - i) % 3 == 0) r += ','; r += s[i]; }
    return r;
}
const size_t kSysExMax = 0xFFFF;   // fm_deliver's message limit
} // namespace

FmRouteTarget::FmRouteTarget(SinkFactory factory) : factory_(std::move(factory)) {}
FmRouteTarget::~FmRouteTarget() { close(); }

std::vector<platform::OutputDeviceInfo> FmRouteTarget::devices() const
{
    platform::OutputDeviceInfo info;
    info.device_id = 0;
    info.name = kFmDeviceName;
    return std::vector<platform::OutputDeviceInfo>(1, info);
}

// ---- FmCore's hooks
double FmRouteTarget::now_frames() const { return static_cast<double>(steady_ns()) * kClockHz / 1e9; }
bool FmRouteTarget::load_ticks(int64_t& t) const { t = steady_ns(); return true; }
uint32_t FmRouteTarget::thread_tag() const
{
    const uint32_t h = static_cast<uint32_t>(std::hash<std::thread::id>()(std::this_thread::get_id()));
    return h != 0 ? h : 1u;
}
void FmRouteTarget::sleep_ms(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

bool FmRouteTarget::start_sink(std::string& error, std::string& detail)
{
    std::lock_guard<std::mutex> g(sink_mutex_);
    return start_sink_locked(error, detail);
}

bool FmRouteTarget::start_sink_locked(std::string& error, std::string& detail)
{
    sink_generation_.fetch_add(1, std::memory_order_acq_rel);   // a new sink counts its gaps from 0
    underrun_base_ = 0;   //
    if (!factory_) { error = "The built-in synth (FM) has no audio output on this device."; return false; }
    const unsigned rate = rate_.load();
    AudioConfig config;
    config.sample_rate = static_cast<int>(rate);   // the engine renders at the stream's own rate: no resampler, the fast path stays open
    config.channels = 2;
    const int ahead = ahead_ms_.load() < 5 ? 5 : ahead_ms_.load();   // "Sound buffer" (ms) = the whole queue
    // the queue is cut into pieces of about kFmPieceMs (at least 3, at most kFmMaxPieces) instead of 3 thirds;
    // the whole queue keeps the user's length. Why: at the phone's own rate (48,000 Hz on the Sony) the system grants the
    // fast track, whose own buffer is only ~9 ms (432 frames), and the render runs inside its callback; a 20 ms third took
    // ~8 ms to make on a little core, so the fast track ran dry 40-60 times in 45 s (audible stutters, project decision of 12-06)
    // although no block was slower than its sound. 5 ms pieces take ~2 ms each.
    constexpr int kFmPieceMs = 5, kFmMaxPieces = 32;
    const size_t total = static_cast<size_t>(rate) * static_cast<size_t>(ahead) / 1000u;
    int count = (ahead + kFmPieceMs / 2) / kFmPieceMs;
    count = count < 3 ? 3 : (count > kFmMaxPieces ? kFmMaxPieces : count);
    config.buffer_count = count;
    const size_t per = total / static_cast<size_t>(count);
    config.frames_per_buffer = per < 64 ? 64 : per;
    config.native_rate = false;
    config.effects = false;   // lowest delay: AAudio keeps its fast, effect-free path (a decision made on the user's behalf, see fms5-1205.md)
    const AudioSink::RenderFn render = [this, rate](int16_t* out, size_t frames) {
        const int64_t t0 = steady_ns();
        release_after_gap(t0);
        FmCore::render(out, static_cast<uint32_t>(frames));
        const int64_t dt = t0 >= 0 ? steady_ns() - t0 : 0;
        blocks_.fetch_add(1, std::memory_order_relaxed);
        if (rate > 0 && auto_buffer_.on()) auto_buffer_.rendered(dt / 1000, static_cast<int64_t>(frames) * 1000000 / rate);
        // slow: making the sound took longer than the sound lasts (the slow-block rule of the Sonivox route)
        if (rate > 0 && dt * static_cast<int64_t>(rate) > static_cast<int64_t>(frames) * 1000000000LL) slow_.fetch_add(1, std::memory_order_relaxed);
    };
    const int requested = kSoundAutomatic;
    int kind = 0;
    std::string note;
    sink_ = factory_(requested, &kind);
    if (!sink_) { error = "The built-in synth (FM) has no audio output on this device."; return false; }
    if (!sink_->start(config, render, error)) {
        if (kind != kSoundAAudio) { detail = error; return false; }
        const std::string why = error;   // AAudio would not start: OpenSL ES, and the note says so
        error.clear();
        sink_ = factory_(kSoundOpenSles, &kind);
        if (!sink_ || !sink_->start(config, render, error)) { detail = why; if (error.empty()) error = "No sound output."; return false; }
        note = "AAudio could not be started (" + why + ") so OpenSL ES is used.";
    }
    OutputInfo info;
    info.kind = kind;
    info.name = sink_->name();
    info.stream_rate = sink_->stream_rate();
    info.callback_frames = sink_->callback_frames();
    info.queue_frames = sink_->queue_frames();
    info.low_latency = sink_->low_latency();
    info.note = note;
    std::lock_guard<std::mutex> g(info_mutex_);
    info_ = info;
    return true;
}

// (sound thread, before a block): the sound output was gone for longer than a message may wait (headphones pulled out and AAudio
// opened again, or the watchdog's restart). The "Drop" and "Drop oldest" choices skip what waited longer, a note's release too, and an organ
// note rang on for good: so every note is let go behind what waits, before the sound goes on. Nothing waiting or skipped: held notes stay.
// The "notes" choices play the releases, Wait gives everything, and after our own restart (resumed_) nothing is skipped.
void FmRouteTarget::release_after_gap(int64_t now_ns)
{
    const int64_t last = last_block_ns_;
    last_block_ns_ = now_ns;
    const uint64_t skipped = late_skipped_.load(std::memory_order_relaxed), before = skipped_seen_;
    skipped_seen_ = skipped;
    const int64_t limit_ms = std::max<int64_t>(100, late_ms_.load(std::memory_order_relaxed));
    if (last == 0 || now_ns - last <= limit_ms * 1000000 || resumed_.load(std::memory_order_relaxed)) return;
    const int rule = wf_now();
    if (rule != static_cast<int>(output::WhenFull::Drop) && rule != static_cast<int>(output::WhenFull::DropOldest)) return;
    if (waiting_now() > 0 || skipped > before) push_entry(nullptr, 0, true);
}

void FmRouteTarget::stop_sink()
{
    std::lock_guard<std::mutex> g(sink_mutex_);
    if (sink_) sink_->stop();   // returns after the last render call
}

double FmRouteTarget::sink_queued_frames()
{
    // The sinks do not read the device's fill level: the part of the queue the system holds behind the buffer being made.
    // asked of the sink, whose stream AAudio may have replaced by itself (another device). Only the sink's own sound thread
    // comes here, and the sink is replaced only after that thread's last call.
    const int q = sink_ ? sink_->queue_frames() - sink_->callback_frames() : 0;
    return q > 0 ? static_cast<double>(q) : 0.0;
}

// (found by an earlier change, measured on the Sony 12-06): the first play after the app starts dropped 49-105 of the
// song's first messages as "too late"; later plays dropped none. The output opens at Play, and a sound output that has been
// silent first takes far more sound than its queue (OpenSL ES at 32,000 Hz: 50 callbacks, ~250 ms, within 8 ms) and then calls
// back no more for up to ~570 ms while the device starts. Messages the player sent meanwhile waited for that one callback, and
// the late-note rule (Drop choices) skipped them as having waited too long. Later plays find the output already running.
// So open() returns only once the system has played sound from the output and the next callback after that has come (the
// start-up sound is played out): the player starts as on a later play. At most kWaitMs (a stuck output is the watchdog's).
void FmRouteTarget::wait_until_playing()
{
    constexpr int kWaitMs = 1500, kStepMs = 2;
    const int64_t end = steady_ns() + static_cast<int64_t>(kWaitMs) * 1000000;
    uint64_t seen = 0;
    uint32_t generation = 0;
    bool played = false;
    while (steady_ns() < end) {
        if (played && generation != sink_generation_.load(std::memory_order_acquire)) played = false;   // a setting started the output again meanwhile
        if (!played) {
            int p;
            {
                std::lock_guard<std::mutex> g(sink_mutex_);
                p = sink_ ? sink_->has_played() : -1;
                generation = sink_generation_.load(std::memory_order_acquire);
            }
            if (p < 0) return;   // this sink cannot tell: no wait (as before)
            if (p > 0) { played = true; seen = blocks_.load(std::memory_order_relaxed); }
        } else if (blocks_.load(std::memory_order_relaxed) > seen) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(kStepMs));
    }
}

// ---- open and close
bool FmRouteTarget::open(uint32_t device_id, std::string& error)
{
    if (device_id != 0) { error = "No such MIDI device."; return false; }
    close();
    std::unique_lock<std::recursive_mutex> sg(sink_lock_);
    last_block_ns_ = 0;   // no sound thread yet
    std::string detail;
    const int r = fm_open(error, detail);
    if (r != 0) {
        if (r == 2 && !detail.empty()) error += " " + detail;
        return false;
    }
    reset_split();
    reset_counters();
    lost_.store(false);
    // (measured on the Sony 12-06): Play opens the output on the output opener's worker thread, so the wait above
    // costs the screen nothing; a live output change opens it while the UI thread waits (a change to FM while playing froze the
    // screen for 41 frames, 615 ms of wait). For that open the wait is owed instead and made by the first message sent (write),
    // on the player's thread: still no message reaches the output before it plays.
    const bool defer = defer_start_wait_.load(std::memory_order_relaxed);
    start_wait_owed_.store(defer, std::memory_order_release);
    start_watchdog();
    {
        std::lock_guard<std::mutex> g(g_open_lock);
        g_open = this;
    }
    // last and without the lock, as SonivoxRouteTarget::open. With it, a sound buffer or sample rate chosen during the wait
    // held the screen's thread until the output had started (up to kWaitMs).
    sg.unlock();
    if (!defer) wait_until_playing();
    return true;
}

void FmRouteTarget::close()
{
    {
        std::lock_guard<std::mutex> g(g_open_lock);
        if (g_open == this) g_open = nullptr;
    }
    stop_watchdog();   // before the sink lock: the watchdog's reopen takes it
    (void)fm_close();
    lost_.store(false);
}

void FmRouteTarget::reset_counters()
{
    blocks_ = 0; slow_ = 0; gaps_slow_ = 0; gaps_dry_ = 0; last_gap_reason_ = 0;
    // Received, Dropped, the engine's figures and the output's own count of gaps stayed as they were
    reset_output_counters();
    reset_core_counts();
    const long long gaps = output_info().underruns;   // takes sink_mutex_ itself, so asked first
    underrun_base_ = gaps > 0 ? gaps : 0;
}

void FmRouteTarget::discard_pending()
{
    auto_buffer_.jump();
    // Stop or a reset: the kept messages were never played; the backlog goes, then all notes off (as Windows' discard_queued)
    stop_discarded_.fetch_add(held_lengths_.size(), std::memory_order_relaxed);
    held_bytes_.clear();
    held_lengths_.clear();
    fm_discard_queued();
}

std::string FmRouteTarget::describe() const
{
    // (project decision of 12-07: no FM-1 firmware wording): the Windows text (FmWinOutput::path_description) with Android's sound output
    return "Built-in synth (FM), played through Android's sound output.";
}

// ---- messages: split the bytes into whole messages, as SonivoxRouteTarget does
void FmRouteTarget::reset_split()
{
    for (int s = 0; s < 2; ++s) { sysex_[s].clear(); in_sysex_[s] = false; sysex_over_[s] = false; running_[s] = 0; part_n_[s] = part_need_[s] = 0; }
    held_bytes_.clear();
    held_lengths_.clear();
}

void FmRouteTarget::hold(const uint8_t* data, size_t length)
{
    held_bytes_.insert(held_bytes_.end(), data, data + length);
    held_lengths_.push_back(static_cast<uint32_t>(length));
}

void FmRouteTarget::push_one(const uint8_t* data, size_t length)   // a file message
{
    if (!held_lengths_.empty()) { hold(data, length); return; }   // behind the kept messages, in order
    in_.fetch_add(1, std::memory_order_relaxed);
    if (fm_deliver(data, length)) return;
    if (released_.load()) { in_.fetch_sub(1, std::memory_order_relaxed); hold(data, length); return; }   // refused at Stop or Pause: kept
    dropped_.fetch_add(1, std::memory_order_relaxed);
}

void FmRouteTarget::push_held()
{
    if (held_lengths_.empty()) return;
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> lengths;
    bytes.swap(held_bytes_);
    lengths.swap(held_lengths_);
    size_t at = 0;
    for (uint32_t length : lengths) { push_one(bytes.data() + at, length); at += length; }
}

void FmRouteTarget::push_messages(const uint8_t* data, size_t length, bool live)
{
    const int s = live ? 1 : 0;
    std::vector<uint8_t>& sx = sysex_[s];
    auto emit = [&](const uint8_t* m, size_t n) {
        if (live) {
            in_.fetch_add(1, std::memory_order_relaxed);
            if (!fm_deliver(m, n)) dropped_.fetch_add(1, std::memory_order_relaxed);
        } else if (test_no_group_) {
            push_one(m, n);
        } else {
            group_bytes_.insert(group_bytes_.end(), m, m + n);
            group_lengths_.push_back(static_cast<uint32_t>(n));
        }
    };
    for (size_t i = 0; i < length; ++i) {
        const uint8_t b = data[i];
        if (b >= 0xF8) { emit(&b, 1); continue; }   // real time: a message of its own, even inside another one
        if (in_sysex_[s]) {
            if (b < 0x80) {
                if (!sysex_over_[s]) {
                    sx.push_back(b);
                    if (sx.size() >= kSysExMax) { sysex_over_[s] = true; sx.clear(); dropped_.fetch_add(1, std::memory_order_relaxed); }   // too long for the engine's list: dropped to its end
                }
                continue;
            }
            if (b == 0xF7) {
                if (!sysex_over_[s]) { sx.push_back(b); emit(sx.data(), sx.size()); }
                sx.clear(); in_sysex_[s] = false; sysex_over_[s] = false;
                continue;
            }
            if (!sysex_over_[s] && !sx.empty()) emit(sx.data(), sx.size());   // another status ends it without F7: what came is handed over
            sx.clear(); in_sysex_[s] = false; sysex_over_[s] = false;
        }
        if (b == 0xF0) { in_sysex_[s] = true; sx.assign(1, b); running_[s] = 0; part_n_[s] = 0; continue; }
        if (b >= 0x80) {
            part_n_[s] = 0;
            const size_t need = message_bytes(b);
            running_[s] = b < 0xF0 ? b : 0;
            if (b == 0xF7) continue;
            if (need <= 1) { emit(&b, 1); continue; }
            part_[s][0] = b; part_n_[s] = 1; part_need_[s] = static_cast<uint8_t>(need);
            continue;
        }
        if (part_n_[s] == 0) {
            if (running_[s] == 0) continue;   // no status to belong to
            part_[s][0] = running_[s];        // running status, written out
            part_n_[s] = 1;
            part_need_[s] = static_cast<uint8_t>(message_bytes(running_[s]));
        }
        part_[s][part_n_[s]++] = b;
        if (part_n_[s] >= part_need_[s]) { emit(part_[s], part_n_[s]); part_n_[s] = 0; }
    }
}

void FmRouteTarget::flush_group()
{
    const size_t n = group_lengths_.size();
    if (n == 0) return;
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> lengths;
    bytes.swap(group_bytes_);
    lengths.swap(group_lengths_);
    if (held_lengths_.empty() && fm_group_ready(n)) {
        std::vector<output::SynthEventBuffer::BatchMessage> msgs(n);
        size_t at = 0;
        for (size_t i = 0; i < n; ++i) { msgs[i].data = bytes.data() + at; msgs[i].length = lengths[i]; at += lengths[i]; }
        in_.fetch_add(n, std::memory_order_relaxed);
        const size_t listed = fm_deliver_group(msgs.data(), n);
        if (listed < n) dropped_.fetch_add(n - listed, std::memory_order_relaxed);   // not whole messages: as push_one counts them
        return;
    }
    size_t at = 0;
    for (uint32_t length : lengths) { push_one(bytes.data() + at, length); at += length; }
}

bool FmRouteTarget::write(const uint8_t* data, size_t length, std::string&)
{
    if (start_wait_owed_.load(std::memory_order_relaxed) && start_wait_owed_.exchange(false, std::memory_order_acq_rel))
        wait_until_playing();   // owed by a live output change's open (see open())
    const bool is_live = app::live_send_active();
    if (!is_live) push_held();
    push_messages(data, length, is_live);
    if (!is_live) flush_group();   //
    return true;
}

// ---- the watchdog: a stalled or lost sound output (as SonivoxRouteTarget), plus the reopen tick after a failed rate change
void FmRouteTarget::start_watchdog()
{
    stop_watchdog();
    gap_prev_generation_ = sink_generation_.load(std::memory_order_acquire);
    gap_prev_underruns_ = 0; gap_prev_slow_ = gap_prev_slow_seen_ = slow_.load(); gap_last_slow_ms_ = -1;
    { std::lock_guard<std::mutex> g(wd_mutex_); wd_stop_ = false; }
    wd_blocks_ = blocks_.load();
    wd_progress_ms_ = steady_ns() / 1000000;
    awaiting_blocks_ = false;
    wd_tick_ = 0;
    auto_buffer_.opened();
    wd_thread_ = std::thread([this] { watchdog_loop(); });
}

void FmRouteTarget::stop_watchdog()
{
    { std::lock_guard<std::mutex> g(wd_mutex_); wd_stop_ = true; }
    wd_cv_.notify_all();
    if (wd_thread_.joinable()) wd_thread_.join();
}

void FmRouteTarget::watchdog_loop()
{
    std::unique_lock<std::mutex> wait_lock(wd_mutex_);
    while (!wd_stop_) {
        wd_cv_.wait_for(wait_lock, std::chrono::milliseconds(wd_period_ms_.load()));
        if (wd_stop_) break;
        wait_lock.unlock();
        {
            const int64_t now_ms = steady_ns() / 1000000;
            const uint64_t b = blocks_.load();
            if (b != wd_blocks_) { wd_blocks_ = b; wd_progress_ms_ = now_ms; awaiting_blocks_ = false; }
            bool stalled = false, sink_lost = false;
            if (!sink_down_.load()) {   // (after a failed rate change reopen_tick below owns the output)
                std::lock_guard<std::mutex> g(sink_mutex_);
                sink_lost = sink_ && sink_->stream_lost();
                if (sink_lost) { wd_progress_ms_ = now_ms; awaiting_blocks_ = true; }
                stalled = now_ms - wd_progress_ms_ > stall_ms_.load();
                if (stalled && sink_ && !sink_lost && open_.load() && !wd_stop_) {
                    std::string e, d;
                    sink_->stop();
                    start_sink_locked(e, d);
                    wd_blocks_ = blocks_.load();
                    wd_progress_ms_ = now_ms;
                    awaiting_blocks_ = true;
                    wd_restarts_.fetch_add(1);
                }
            } else { wd_progress_ms_ = now_ms; awaiting_blocks_ = true; }   // no output, so no block is due: without this an output that came back after stall_ms_ was stopped and started once more before its first block
            if (++wd_tick_ % 10 == 0) reopen_tick();   // every 250 ms; it starts the output again about once a second while it is down
            lost_.store(sink_lost || stalled || awaiting_blocks_ || sink_down_.load(), std::memory_order_relaxed);
            poll_gaps();
            if (auto_buffer_.due(10)) auto_buffer_tick();
        }
        wait_lock.lock();
    }
}

void FmRouteTarget::poll_gaps()
{
    long long under = -1;
    int delay_ms = 0;
    uint32_t generation = 0;
    if (sink_mutex_.try_lock()) {
        if (sink_) { under = sink_->underruns(); delay_ms = sink_->underrun_delay_ms(); }
        generation = sink_generation_.load(std::memory_order_acquire);
        sink_mutex_.unlock();
    }
    const uint64_t slow = slow_.load();
    const int64_t now_ms = steady_ns() / 1000000;
    if (slow < gap_prev_slow_seen_) gap_prev_slow_seen_ = gap_prev_slow_ = 0;   // the statistics were reset: slow blocks count from 0 again
    if (slow > gap_prev_slow_seen_) { gap_prev_slow_seen_ = slow; gap_last_slow_ms_ = now_ms; }
    if (under < 0) return;
    if (generation != gap_prev_generation_) {
        gap_prev_generation_ = generation;
        gap_prev_underruns_ = 0;
        gaps_slow_.store(0, std::memory_order_relaxed); gaps_dry_.store(0, std::memory_order_relaxed); last_gap_reason_.store(0, std::memory_order_relaxed);
    }
    if (under > gap_prev_underruns_) {
        const uint64_t grew = static_cast<uint64_t>(under - gap_prev_underruns_);
        if (gap_from_slow_block(slow, gap_prev_slow_, delay_ms, now_ms, gap_last_slow_ms_)) { gaps_slow_.fetch_add(grew, std::memory_order_relaxed); last_gap_reason_.store(1, std::memory_order_relaxed); }
        else { gaps_dry_.fetch_add(grew, std::memory_order_relaxed); last_gap_reason_.store(3, std::memory_order_relaxed); }
    }
    gap_prev_underruns_ = under;
    gap_prev_slow_ = slow;
}

// the watchdog thread, four times a second while the box is on (as FmLinuxOutput::auto_buffer_tick). A raise stops and
// starts the sound output only; the engine keeps its state and the messages wait, as when the value is typed.
void FmRouteTarget::auto_buffer_tick()
{
    std::unique_lock<std::recursive_mutex> guard(sink_lock_, std::try_to_lock);
    if (!guard.owns_lock() || !open_.load() || sink_down_.load()) return;
    AutoSoundBuffer::Reading r;
    {
        std::lock_guard<std::mutex> g(sink_mutex_);
        if (!sink_ || sink_->stream_lost()) return;   // the new stream forgets the earlier gaps (stream_changes)
        const long long gaps = sink_->underruns();
        if (gaps < 0) return;                         // this output cannot count them
        r.gaps = static_cast<uint64_t>(gaps);
        r.devices = (static_cast<uint64_t>(sink_generation_.load()) << 32) + sink_->stream_changes();
        const int rate = static_cast<int>(rate_.load());
        r.ahead_ms = rate > 0 ? static_cast<int>(static_cast<int64_t>(sink_->queue_frames()) * 1000 / rate) : 0;
    }
    r.now_ms = steady_ns() / 1000000;
    r.setting_ms = ahead_ms_.load();
    fmsynth_stats_t st;
    r.sounding = fmsynth_stats(&st) == 0 && st.voices > 0;
    const int ms = auto_buffer_.step(r);
    if (ms <= r.setting_ms) return;
    {
        std::lock_guard<std::mutex> g(vals_lock_);
        if (vals_[synths::kFmBufferMs] != r.setting_ms) return;   // the user has just chosen another value: that one stays
        vals_[synths::kFmBufferMs] = ms;
        ahead_ms_ = ms;
    }
    std::string e, d;
    stop_sink();
    if (!restart_sink(e, d)) sink_down_ = true;   // the next ticks open it again
    auto_buffer_.raised();
    settings_changed();   // the app saves
}

// ---- information
FmRouteTarget::VoiceInfo FmRouteTarget::voice_info() const
{
    VoiceInfo v;
    v.in_force = voices_in_force_.load();
    v.refused_at = voices_refused_at_.load();
    v.refused = voices_refused_.load();
    v.restored = voices_restored_.load();
    v.engine_max = fmsynth_voice_max();
    v.pool = fmsynth_voice_pool();
    return v;
}

FmRouteTarget::OutputInfo FmRouteTarget::output_info() const
{
    std::lock_guard<std::mutex> g(info_mutex_);
    OutputInfo o = info_;
    if (sink_mutex_.try_lock()) {
        if (sink_) o.underruns = sink_->underruns();
        // the figures of the stream that plays now, as SonivoxRouteTarget::output_info; without one the last ones stay
        if (sink_ && !sink_->stream_lost() && sink_->stream_rate() > 0 && sink_->queue_frames() > 0) {
            o.stream_rate = sink_->stream_rate();
            o.callback_frames = sink_->callback_frames();
            o.queue_frames = sink_->queue_frames();
            o.low_latency = sink_->low_latency();
        }
        sink_mutex_.unlock();
    }
    return o;
}

std::vector<std::string> FmRouteTarget::statistics() const
{
    std::vector<std::string> lines;
    // (project decision of 12-07)
    // (project decision of 12-17Built-in synth (FM: the FM synthesizer engine (PC profile), " with
    // "Sample rate: ""): the desktop players' lines word for word (synths/win-integrated/fm_win_output.cpp statistics() says what each
    // figure counts); the sound output and Sound gaps lines below keep Android's own figures in the same "Label: value" form.
    lines.push_back("Sample rate: " + count_text(static_cast<uint64_t>(sample_rate())) + " Hz");
    if (sink_down_.load()) lines.push_back(std::string("The sound output stopped. ") + reopen_sentence());
    const std::string note = rate_note();
    if (!note.empty()) lines.push_back(note);
    const VoiceInfo v = voice_info();
    lines.push_back("Voice limit: " + count_text(static_cast<uint64_t>(v.in_force)) + "    Maximum: " + count_text(v.engine_max) + "    Voices reserved: " +
                    count_text(v.pool) + "    Engine resets: " + count_text(v.restored));
    if (v.refused_at != 0)
        lines.push_back("Refused voice limit: " + count_text(static_cast<uint64_t>(v.refused_at)) + " (not enough memory)    Times: " + count_text(v.refused));
    std::string in_line = "Received: " + count_text(messages_in()) + "    Dropped: " + count_text(messages_dropped());
    if (late_skipped() != 0) in_line += " (" + count_text(late_skipped()) + " too late)";
    if (stop_discarded() != 0) in_line += "    Skipped at Stop: " + count_text(stop_discarded());
    lines.push_back(in_line);
    lines.push_back("Queued: " + count_text(behind_now()) + "    Blocks carried over: " + count_text(carried_.load()));
    EngineCounts st;   // since the last reset of the statistics
    if (engine_counts(st)) {
        lines.push_back("Given to engine: " + count_text(st.received) + "    Refused: " + count_text(st.refused) + "    Played: " + count_text(st.played) +
                        "    Late: " + count_text(st.late));
        lines.push_back("Voices playing: " + count_text(st.voices) + "    Most: " + count_text(st.most));
    }
    const AutoVoiceReading al = auto_voice_reading();   // item 6 (project decision of 12-11): the automatic voice limit, shown as off when disabled (the player's own rule)
    if (open_.load()) {
        if (al.enabled) lines.push_back("Automatic voice limit: on    Cap: " + count_text(al.cap) + "    Allowed now: " + count_text(al.allowed) + "    Faded out: " + count_text(al.faded));
        else lines.push_back("Automatic voice limit: off");
    }
    const OutputInfo o = output_info();
    if (o.name && *o.name) {
        // (seen on the Sony 12-07: "rate unknown" at 48,000 Hz): a sink that does not report a rate of its own (OpenSL ES)
        // runs its stream at the rate it was opened with, which is the synth's.
        const int stream_rate = o.stream_rate > 0 ? o.stream_rate : static_cast<int>(sample_rate());
        // while the device is gone the player says so, in the words of the Sonivox page (SynthTabText). After a failed setting
        // change the line above says it already.
        const bool stopped = output_lost() && !sink_down_.load();
        std::string s = stopped ? std::string("Sound output: Stopped by Android \xE2\x80\x94 retrying") : std::string("Sound output: ") + o.name + "    Rate: " + (stream_rate > 0 ? count_text(static_cast<uint64_t>(stream_rate)) + " Hz" : std::string("unknown")) +
                        "    Callback: " + count_text(static_cast<uint64_t>(o.callback_frames)) + " frames";
        const long long gap_base = underrun_base_.load();   // since the last reset; a count below the base has started again
        if (o.underruns >= 0) s += "    Sound gaps: " + count_text(static_cast<uint64_t>(o.underruns >= gap_base ? o.underruns - gap_base : o.underruns));
        lines.push_back(s);
        if (!o.note.empty()) lines.push_back(o.note);
    }
    lines.push_back("Sound gaps: " + count_text(gaps_slow() + gaps_dry()) + " (slow block " + count_text(gaps_slow()) + ", ran dry " + count_text(gaps_dry()) +
                    ")    Slow blocks: " + count_text(slow_blocks()));
    return lines;
}

// ---- the process's one FM target, and the proxy BatchingOutput owns
FmRouteTarget& fm_route_instance()
{
    static FmRouteTarget* const instance = new FmRouteTarget(
#ifdef __ANDROID__
        FmRouteTarget::SinkFactory([](int choice, int* resolved) { return make_audio_sink(choice, resolved); })
#else
        FmRouteTarget::SinkFactory()
#endif
    );
    // FM follows the player's event-buffer "When full" choice (the one Sonivox follows: evbuf_when_full, set by
    // SynthMidiRoute.nativeSetEventBufferSettings; FM has no choice of its own and no hand-written key on Android). FmCore's Wait slows
    // the sender (nothing lost) and its Drop choices skip late messages, the same as on Windows and Linux.
    static const bool followed = (instance->follow_when_full(&global_synth_settings().evbuf_when_full), true);
    (void)followed;
    return *instance;
}

namespace {
class FmRouteProxy : public RouteTarget {
public:
    const char* name() const override { return fm_route_instance().name(); }
    std::vector<platform::OutputDeviceInfo> devices() const override { return fm_route_instance().devices(); }
    bool open(uint32_t id, std::string& error) override { return fm_route_instance().open(id, error); }
    void close() override { fm_route_instance().close(); }
    void release() override { fm_route_instance().close(); }
    bool is_open() const override { return fm_route_instance().is_open(); }
    bool write(const uint8_t* d, size_t n, std::string& e) override { return fm_route_instance().write(d, n, e); }
    bool write_live(const uint8_t* d, size_t n, std::string& e) override { return fm_route_instance().write(d, n, e); }
    void discard_pending() override { fm_route_instance().discard_pending(); }
    void release_sender() override { fm_route_instance().release_sender(); }
    void resume_sender() override { fm_route_instance().resume_sender(); }
    std::string describe() const override { return fm_route_instance().describe(); }
};
} // namespace

std::unique_ptr<RouteTarget> make_fm_route_target()
{
#ifdef __ANDROID__
    return std::unique_ptr<RouteTarget>(new FmRouteProxy());
#else
    return nullptr;
#endif
}

FmRouteTarget* fm_route_open_target()
{
    std::lock_guard<std::mutex> g(g_open_lock);
    return g_open;
}

} // namespace android
} // namespace midibn

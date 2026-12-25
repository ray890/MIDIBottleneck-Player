// MIDI In live playback: see midibn/app/live_input.h.
#include "midibn/app/live_input.h"

#include "midibn/format/display_format.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <chrono>
#include <new>
#include <thread>

namespace midibn {
namespace app {

using models::EventView;

// ------------------------------------------------------------------ SharedOutputHub

namespace {
// true on a thread while it is inside a send of the live view (see live_send_active in the header).
thread_local bool t_live_send = false;
struct LiveSendMark {
    explicit LiveSendMark(bool live) : saved_(t_live_send) { if (live) t_live_send = true; }
    ~LiveSendMark() { t_live_send = saved_; }
    bool saved_;
};
} // namespace

bool live_send_active() { return t_live_send; }

namespace {
std::atomic<bool> g_live_skips_queue{true};
} // namespace
bool live_skips_queue() { return g_live_skips_queue.load(std::memory_order_relaxed); }
void set_live_skips_queue(bool skip) { g_live_skips_queue.store(skip, std::memory_order_relaxed); }

class SharedOutputHub::View : public platform::MidiOutput {
public:
    View(std::shared_ptr<SharedOutputHub> hub, bool live) : hub_(std::move(hub)), live_(live) {}
    const char* backend_name() const override { return hub_->real_->backend_name(); }
    std::vector<platform::OutputDeviceInfo> enumerate() const override { return hub_->real_->enumerate(); }
    platform::OutputStatus open(uint32_t) override { return platform::OutputStatus::success(); }   // the controller owns open / close
    platform::OutputStatus close() override { return platform::OutputStatus::success(); }
    bool is_open() const override { return hub_->real_->is_open(); }
    platform::OutputStatus send_short(uint32_t packed) override
    {
        std::unique_lock<std::mutex> lock(hub_->mutex_, std::defer_lock);
        if (!take_lock(lock)) return platform::OutputStatus::success();
        if (live_) { track(packed); count_live_send(); }
        LiveSendMark mark(live_);
        platform::OutputStatus status = hub_->real_->send_short(packed);
        if (!live_) refused_on_release_ = hub_->real_->take_refused_on_release();
        return status;
    }
    // the same as send_short (same lock, live tracking, "refused on release" read under the lock), but it
    // calls the real output's cheap form, so no status object is built per message.
    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override
    {
        std::unique_lock<std::mutex> lock(hub_->mutex_, std::defer_lock);
        if (!take_lock(lock)) return true;
        if (live_) { track(packed); count_live_send(); }
        LiveSendMark mark(live_);
        const bool sent = hub_->real_->try_send_short(packed, failure);
        if (!live_) refused_on_release_ = hub_->real_->take_refused_on_release();
        return sent;
    }
    // (U4, project decision of 12-10): the song's
    // view passes the engine's send groups on when the real output takes groups itself, so song sends during MIDI In keep the
    // real output's one-lock-per-group path (they went one by one before). The hub's lock is taken once per piece of at most
    // kViewGroupPiece messages instead of once per message; a live message waits at most for one piece (the 16 is this
    // helper's judgement: about a quarter of the engine's largest group, so MIDI In latency stays close to one message's).
    // Each message is sent exactly as try_send_short above would (same order, same real output calls); the refused mark is read
    // under the lock right after each piece, and the real output's group stops right after a refused message (its contract),
    // so the mark belongs to the last message handed over and the engine sees it as after a single send. The live view and an
    // output that sends one by one are unchanged.
    bool takes_short_groups() const override { return !live_ && hub_->real_->takes_short_groups(); }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override
    {
        if (live_) return MidiOutput::try_send_short_group(packed, count, processed, failure);
        while (processed < count) {
            const uint32_t piece = count - processed < kViewGroupPiece ? count - processed : kViewGroupPiece;
            uint32_t done = 0;
            bool sent = false;
            {
                std::lock_guard<std::mutex> lock(hub_->mutex_);
                struct Advance {   // `processed` stays right when the real output throws (its `done` is right then too)
                    uint32_t& processed; const uint32_t& done;
                    ~Advance() { processed += done; }
                } advance{processed, done};
                sent = hub_->real_->try_send_short_group(packed + processed, piece, done, failure);
                if (done > piece) done = piece;
                refused_on_release_ = hub_->real_->take_refused_on_release();
            }
            if (!sent) return false;
            if (refused_on_release_ || done < piece) return true;   // stopped early: the engine reads the mark and sends the rest again
        }
        return true;
    }
    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override
    {
        std::unique_lock<std::mutex> lock(hub_->mutex_, std::defer_lock);
        if (!take_lock(lock)) return platform::OutputStatus::success();
        if (live_) count_live_send();
        LiveSendMark mark(live_);
        platform::OutputStatus status = hub_->real_->send_long(fragment);
        if (!live_) refused_on_release_ = hub_->real_->take_refused_on_release();
        return status;
    }
    // (review waitrestart P3-3): the song's view is the song engine's output, so the engine's Stop must reach a
    // song sender waiting in the real output (the built-in synth's full event buffer in Wait), its next start must let
    // sends wait again, and a message refused at that Stop must be known as such (read under the hub's lock, right after
    // that send, so a live send in between cannot hide it). The live view leaves them alone: the live engine stopping
    // must not refuse the song's messages. These two never take the hub's lock (a waiting sender holds it).
    // DD-629: for the live view they end only the wait for the song's reset (take_lock); the real output is not told.
    void release_blocked_sender() override { if (!live_) hub_->real_->release_blocked_sender(); else hub_->live_released_ = true; }
    void resume_blocked_sender() override { if (!live_) hub_->real_->resume_blocked_sender(); else hub_->live_released_ = false; }
    bool take_refused_on_release() override { const bool r = refused_on_release_; refused_on_release_ = false; return r; }
    const platform::MidiOutput* sends_to() const override { return live_ ? this : hub_->real_->sends_to(); }
    void restart_statistics() override { if (!live_) hub_->real_->restart_statistics(); }   
    // the song's view reports MIDI In's sends to the shared device, so the song engine's next Stop or Start
    // resets it again (skips that reset only when nothing was sent since the last one).
    uint64_t sends_by_others() const override { return live_ ? 0 : hub_->live_sends_.load(); }
    platform::OutputStatus reset() override
    {
        SongSilencing silencing(*hub_, !live_);
        std::unique_lock<std::mutex> lock(hub_->mutex_, std::defer_lock);
        if (!take_lock(lock)) return platform::OutputStatus::success();   // the song's reset ends the live notes too
        return live_ ? release_live_notes() : hub_->real_->reset();
    }
    platform::OutputStatus panic() override
    {
        SongSilencing silencing(*hub_, !live_);
        std::unique_lock<std::mutex> lock(hub_->mutex_, std::defer_lock);
        if (!take_lock(lock)) return platform::OutputStatus::success();
        if (!live_) clear_all();
        return live_ ? release_live_notes() : hub_->real_->panic();
    }
    bool sysex_supported() const override { return hub_->real_->sysex_supported(); }
    std::string sysex_disabled_reason() const override { return hub_->real_->sysex_disabled_reason(); }
    void set_source_file(const std::string& path) override
    {
        if (live_) return;   // DD-629: before the lock, which a synth's reset can hold for seconds
        std::lock_guard<std::mutex> lock(hub_->mutex_);
        hub_->real_->set_source_file(path);
    }
    std::string path_description() const override { return hub_->real_->path_description(); }
    bool driver_stopped_answering() const override { return hub_->real_->driver_stopped_answering(); }
    // Batches are not forwarded: a batch holds the real output's own guard across several calls, which could meet the
    // other engine's call inside this hub's mutex.

private:
    // DD-629: a synth's reset after the song's Stop can hold the hub's lock for seconds. A played key waits for it, but when the
    // live engine stops (MIDI In turned off, the window closed, another output) its sender must not: before, that took the
    // engine's whole limit of 4 seconds on the window's thread. False: not sent (refused, as at a Stop).
    struct SongSilencing {
        SongSilencing(SharedOutputHub& hub, bool on) : hub_(hub), on_(on) { if (on_) hub_.song_silencing_.fetch_add(1); }
        ~SongSilencing() { if (on_) hub_.song_silencing_.fetch_sub(1); }
        SongSilencing(const SongSilencing&) = delete;
        SongSilencing& operator=(const SongSilencing&) = delete;
        SharedOutputHub& hub_;
        const bool on_;
    };
    bool take_lock(std::unique_lock<std::mutex>& lock)
    {
        if (live_) {
            refused_on_release_ = false;
            while (!lock.try_lock()) {
                if (hub_->song_silencing_.load() == 0) { lock.lock(); return true; }
                if (hub_->live_released_.load()) { refused_on_release_ = true; return false; }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            return true;
        }
        lock.lock();
        return true;
    }
    void track(uint32_t packed)
    {
        const uint8_t status = static_cast<uint8_t>(packed & 0xFF);
        const uint8_t note = static_cast<uint8_t>((packed >> 8) & 0x7F);
        const uint8_t velocity = static_cast<uint8_t>((packed >> 16) & 0x7F);
        const unsigned kind = status & 0xF0u;
        if (kind != 0x80u && kind != 0x90u) return;
        uint8_t& bits = hub_->live_held_[status & 0x0Fu][note >> 3];
        const uint8_t mask = static_cast<uint8_t>(1u << (note & 7u));
        if (kind == 0x90u && velocity != 0) bits = static_cast<uint8_t>(bits | mask);
        else bits = static_cast<uint8_t>(bits & ~mask);
    }
    void clear_all() { for (auto& channel : hub_->live_held_) channel.fill(0); }
    void count_live_send() { hub_->live_sends_.fetch_add(1); }   // see sends_by_others
    platform::OutputStatus release_live_notes()
    {
        LiveSendMark mark(true);
        platform::OutputStatus result = platform::OutputStatus::success();
        for (unsigned channel = 0; channel < 16; ++channel)
            for (unsigned note = 0; note < 128; ++note) {
                uint8_t& bits = hub_->live_held_[channel][note >> 3];
                const uint8_t mask = static_cast<uint8_t>(1u << (note & 7u));
                if ((bits & mask) == 0) continue;
                bits = static_cast<uint8_t>(bits & ~mask);
                count_live_send();
                platform::OutputStatus status = hub_->real_->send_short(0x80u | channel | (note << 8));
                if (!status.ok() && result.ok()) result = status;
            }
        return result;
    }
    static constexpr uint32_t kViewGroupPiece = 16;   // see try_send_short_group
    std::shared_ptr<SharedOutputHub> hub_;
    bool live_;
    bool refused_on_release_ = false;   // sending thread only (the live view: refused by take_lock)
};

SharedOutputHub::SharedOutputHub(std::shared_ptr<platform::MidiOutput> real) : real_(std::move(real)) {}

std::shared_ptr<platform::MidiOutput> SharedOutputHub::song_view()
{
    std::shared_ptr<platform::MidiOutput> view = song_view_.lock();
    if (!view) { view = std::make_shared<View>(shared_from_this(), false); song_view_ = view; }
    return view;
}

std::shared_ptr<platform::MidiOutput> SharedOutputHub::live_view()
{
    std::shared_ptr<platform::MidiOutput> view = live_view_.lock();
    if (!view) { view = std::make_shared<View>(shared_from_this(), true); live_view_ = view; }
    return view;
}

// ------------------------------------------------------------------ LiveEventStore

struct LiveEventStore::Segment {
    EventView events[kSegmentEvents];
    std::unique_ptr<std::vector<uint8_t>> sysex[kSegmentEvents];
};

LiveEventStore::LiveEventStore()
{
    for (auto& s : segments_) s.store(nullptr);
}

LiveEventStore::~LiveEventStore()
{
    for (auto& s : segments_) delete s.load();
}

bool LiveEventStore::append(int64_t micros, uint8_t status, uint8_t data1, uint8_t data2, const uint8_t* sysex,
    size_t sysexLength, int source)
{
    const int32_t index = appended_.load(std::memory_order_relaxed);
    if (index >= kCapacity - 1) return false;
    Segment* segment = segments_[static_cast<size_t>(index / kSegmentEvents)].load(std::memory_order_relaxed);
    if (segment == nullptr) {
        segment = new Segment();
        segments_[static_cast<size_t>(index / kSegmentEvents)].store(segment, std::memory_order_release);
    }
    const int32_t within = index % kSegmentEvents;
    EventView v;
    if (sysex != nullptr) {
        v = EventView::create(micros, micros, source, EventKind::SystemExclusive, -1, 0xF0, index,
            sysexLength > 1 ? sysex[1] : 0, sysexLength > 2 ? sysex[2] : 0, static_cast<int>(std::min<size_t>(sysexLength, 3)));
        v.bytes[0] = 0xF0;
        v.data_length = static_cast<int32_t>(sysexLength);
        if (sysexLength > 3) segment->sysex[within].reset(new std::vector<uint8_t>(sysex, sysex + sysexLength));
    }
    else if (status >= 0xF0) {
        const int length = status == 0xF2 ? 3 : (status == 0xF1 || status == 0xF3) ? 2 : 1;
        v = EventView::create(micros, micros, source, EventKind::SystemMessage, -1, status, index, data1, data2, length);
    }
    else {
        const unsigned high = status & 0xF0u;
        const EventKind kind = high == 0x80 ? EventKind::NoteOff : high == 0x90 ? EventKind::NoteOn
            : high == 0xA0 ? EventKind::PolyphonicAftertouch : high == 0xB0 ? EventKind::ControlChange
            : high == 0xC0 ? EventKind::ProgramChange : high == 0xD0 ? EventKind::ChannelAftertouch : EventKind::PitchBend;
        const int length = (high == 0xC0 || high == 0xD0) ? 2 : 3;
        v = EventView::create(micros, micros, source, kind, status & 0x0F, status, index, data1, data2, length);
    }
    segment->events[within] = v;
    appended_.store(index + 1, std::memory_order_release);
    return true;
}

EventView LiveEventStore::at(int32_t index) const
{
    const int32_t published = appended();
    if (index >= published)   // the placeholder (and anything past it)
        return EventView::create(kFarFutureMicroseconds, kFarFutureMicroseconds, 0, EventKind::SystemMessage, -1, 0xFE,
            published, 0, 0, 0);
    const Segment* segment = segments_[static_cast<size_t>(index / kSegmentEvents)].load(std::memory_order_acquire);
    return segment->events[index % kSegmentEvents];
}

void LiveEventStore::copy_payload(int32_t sourceIndex, uint8_t* destination, size_t length) const
{
    if (sourceIndex < 0 || sourceIndex >= appended()) return;
    const Segment* segment = segments_[static_cast<size_t>(sourceIndex / kSegmentEvents)].load(std::memory_order_acquire);
    const std::vector<uint8_t>* bytes = segment->sysex[sourceIndex % kSegmentEvents].get();
    if (bytes != nullptr) std::memcpy(destination, bytes->data(), std::min(length, bytes->size()));
}

// ------------------------------------------------------------------ LiveInputSession

LiveInputSession::LiveInputSession(const Environment& environment)
    : env_(environment), engine_(environment.services)
{
    frequency_ = std::max<int64_t>(1, env_.services->clock().frequency());
    engine_.set_chase_midi_state_on_play_seek(false);
    engine_.set_preserve_playback_queue_on_pause_seek(false);   // the ordered modes need a finite source
    engine_.set_output_paced_timeline(false);
    engine_.set_playback_failed_handler([this](const engine::EngineError& error) {
        engine_failed_.store(1);
        std::lock_guard<std::mutex> lock(problem_mutex_);
        problem_ = "MIDI In stopped playing: the MIDI output reported an error.\n\nDetails: " + error.message;
    });
    feed_->set_closer([this](engine::SharedLiveFeed::Owner owner) { close_shared_run(owner); });   //
}

LiveInputSession::~LiveInputSession()
{
    feed_->set_closer(nullptr);   // waits for a closing song engine to leave this session
    shared_engine_ = nullptr;     // the song engine may already be gone (the controller destroys it first)
    stop();
}

// attached only while MIDI In runs with "Live notes skip the song's queue" off (ticked, the song engine
// keeps its fast compact paths). Control thread only.
void LiveInputSession::sync_shared_attach(engine::PlaybackEngine* song_engine)
{
    engine::PlaybackEngine* want = running_ && !live_skips_queue() ? song_engine : nullptr;
    if (want == shared_engine_) return;
    if (shared_engine_ != nullptr) shared_engine_->attach_shared_live(nullptr);
    shared_engine_ = want;
    if (want != nullptr) want->attach_shared_live(feed_);
}

// The song engine ends its run's sharing: what it had not taken plays here, before anything that arrives later (the
// feed is closed under mutex_, which accept() holds while it pushes).
void LiveInputSession::close_shared_run(engine::SharedLiveFeed::Owner owner)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<engine::SharedLiveFeed::Item> left;
        if (!feed_->close_for(owner, left) || left.empty()) return;
        if (shared_stopped_) {
            // MIDI In is off (its keys were ended through the queue, see stop), so nothing new plays.
            // (review N1): but a release handed back by a Wait-mode restart that kept the song's backlog may end
            // a note the run already sent (no silence follows such a restart): the real queued Note Off / Sustain off
            // goes back to the song's engine, which sends it right behind that backlog (or silences anyway).
            std::vector<engine::SharedLiveFeed::Item> releases;
            for (engine::SharedLiveFeed::Item& m : left) {
                const unsigned kind = m.status & 0xF0u;
                if (m.sysex.empty() && (kind == 0x80u || (kind == 0x90u && m.data2 == 0) || (pedal_bit(m.status, m.data1) != 0 && m.data2 < 64)))
                    releases.push_back(std::move(m));
            }
            if (!releases.empty()) feed_->give_back(releases);
            return;
        }
        const int64_t stamp = env_.services->clock().now_ticks();
        for (const engine::SharedLiveFeed::Item& m : left) {
            const uint8_t* sysex = m.sysex.empty() ? nullptr : m.sysex.data();
            // (review F1): what is handed back sounds here, so its key's or pedal's later release must
            // come here too, not go into a later run's queue (the note would sound on until MIDI In is turned off).
            const unsigned kind = m.status & 0xF0u;
            const size_t ch = m.status & 0x0Fu;
            const int pedalBit = pedal_bit(m.status, m.data1);
            if (sysex == nullptr && kind == 0x90u && m.data2 != 0 && m.data1 < 128) {
                shared_held_[ch][m.data1] = false;
                own_held_[ch][m.data1] = true;
            }
            else if (sysex == nullptr && (kind == 0x80u || kind == 0x90u) && m.data1 < 128) {
                shared_held_[ch][m.data1] = false;
                own_held_[ch][m.data1] = false;
            }
            else if (sysex == nullptr && pedalBit != 0) {
                shared_pedals_[ch] = static_cast<uint8_t>(shared_pedals_[ch] & ~pedalBit);
                own_pedals_[ch] = static_cast<uint8_t>(m.data2 >= 64 ? (own_pedals_[ch] | pedalBit) : (own_pedals_[ch] & ~pedalBit));
            }
            play_own_locked(stamp, m.source, m.status, m.data1, m.data2, sysex, m.sysex.size());
        }
    }
    engine_.notify_source_grown();
}

// plays one message on MIDI In's own engine (or keeps it for the engine's next start); false when it is
// lost (counted). Under mutex_.
bool LiveInputSession::play_own_locked(int64_t stamp, int source, uint8_t status, uint8_t data1, uint8_t data2,
    const uint8_t* sysex, size_t sysexLength)
{
    if (restarting_ || !store_) {
        if (waiting_.size() >= 16384) { lost_at_input_.fetch_add(1); return false; }
        Waiting w;
        w.stamp = stamp; w.status = status; w.data1 = data1; w.data2 = data2; w.source = source;
        if (sysex != nullptr) w.sysex.assign(sysex, sysex + sysexLength);
        waiting_.push_back(std::move(w));
        return true;
    }
    if (!store_->append(micros_since_origin(stamp), status, data1, data2, sysex, sysexLength, source)) {
        lost_at_input_.fetch_add(1);
        return false;
    }
    return true;
}

std::vector<platform::InputDeviceInfo> LiveInputSession::devices() const
{
    return env_.list_inputs ? env_.list_inputs() : std::vector<platform::InputDeviceInfo>();
}

int64_t LiveInputSession::micros_since_origin(int64_t stamp) const
{
    const int64_t d = stamp - origin_stamp_;
    if (d <= 0) return 0;
    return (d / frequency_) * 1000000 + (d % frequency_) * 1000000 / frequency_;
}

namespace {

// The forward-only queue: Drop with a queue limited by length, no slowdown, and Apply queue limit without slowdown.
bool forward_only(engine::PlaybackEngine& s, engine::ProcessingMode mode)
{
    return mode == engine::ProcessingMode::Drop && !s.simulate_slowdown() && s.apply_queue_limit_without_slowdown();
}

} // namespace

LiveInputSession::RunSettings LiveInputSession::run_settings(engine::PlaybackEngine& s, engine::ProcessingMode mode)
{
    RunSettings r;
    if (mode == engine::ProcessingMode::Drop) {
        const bool forward = forward_only(s, mode);
        r.loop = (forward ? 1 : 0) | (s.queue_age_limit_enabled() ? 2 : 0);
        if (forward) r.limit = s.queue_length_limit();
    }
    else if (mode == engine::ProcessingMode::PerNoteIntervalGate || mode == engine::ProcessingMode::DelayedNoteOff) {
        const bool limited = s.interval_polyphony_limit_enabled();
        r.loop = (limited ? 1 : 0) | (s.scale_note_interval_by_traffic() ? 2 : 0);
        if (limited) r.limit = s.interval_polyphony_limit();
        r.interval = s.processing_microseconds();
    }
    return r;
}

void LiveInputSession::copy_settings(engine::PlaybackEngine& s, engine::ProcessingMode mode)
{
    if (engine_.simulate_slowdown() != s.simulate_slowdown()) engine_.set_simulate_slowdown(s.simulate_slowdown());
    if (engine_.apply_queue_limit_without_slowdown() != s.apply_queue_limit_without_slowdown())
        engine_.set_apply_queue_limit_without_slowdown(s.apply_queue_limit_without_slowdown());
    if (engine_.scale_note_interval_by_traffic() != s.scale_note_interval_by_traffic())
        engine_.set_scale_note_interval_by_traffic(s.scale_note_interval_by_traffic());
    if (engine_.interval_polyphony_limit_enabled() != s.interval_polyphony_limit_enabled())
        engine_.set_interval_polyphony_limit_enabled(s.interval_polyphony_limit_enabled());
    if (engine_.interval_polyphony_limit() != s.interval_polyphony_limit()) engine_.set_interval_polyphony_limit(s.interval_polyphony_limit());
    if (engine_.queue_length_limit() != s.queue_length_limit()) engine_.set_queue_length_limit(s.queue_length_limit());
    if (engine_.queue_age_limit_enabled() != s.queue_age_limit_enabled()) engine_.set_queue_age_limit_enabled(s.queue_age_limit_enabled());
    if (engine_.queue_age_limit_microseconds() != s.queue_age_limit_microseconds())
        engine_.set_queue_age_limit_microseconds(s.queue_age_limit_microseconds());
    // DD-629: a forward-only queue cannot take back what was sent. Play refuses such a policy with a message, but the choice can
    // stand while nothing plays: MIDI In then uses the policy that message recommends instead of stopping with an error.
    models::OverflowPolicy policy = s.overflow_policy();
    if (forward_only(s, mode) && policy != models::OverflowPolicy::DropNewest) policy = models::OverflowPolicy::DropIncomingCompleteNotes;
    if (engine_.overflow_policy() != policy) engine_.set_overflow_policy(policy);
    if (engine_.service_duration_mode() != s.service_duration_mode() || engine_.processing_microseconds() != s.processing_microseconds() ||
        engine_.midi_bitrate() != s.midi_bitrate() || engine_.events_per_second() != s.events_per_second())
        engine_.set_service_configuration(s.service_duration_mode(), s.processing_microseconds(), s.midi_bitrate(), s.events_per_second());
    // review gap step 1): with "Live notes skip the song's queue" off, the keys that sound on
    // MIDI In's own engine (no song run takes them: stopped, paused (also a preserved Pause), ended) follow the song's
    // Channels window too: mute and solo (channel on/off) and the forced values. Ticked, MIDI In's own engine plays every
    // channel with no forced value, as before. Applying an unchanged value is never repeated.
    const bool shared = !live_skips_queue();
    for (int ch = 0; ch < 16; ++ch) {
        const bool enabled = shared ? s.is_channel_enabled(ch) : true;
        if (engine_.is_channel_enabled(ch) != enabled) engine_.set_channel_enabled(ch, enabled);
        const engine::ChannelNoteRule notes = shared ? s.channel_note_rule(ch) : engine::ChannelNoteRule();
        if (engine_.channel_note_rule(ch) != notes) engine_.set_channel_note_rule(ch, notes);
        for (int a = 0; a < kChannelAttributeCount; ++a) {
            const ChannelAttribute attribute = static_cast<ChannelAttribute>(a);
            const int32_t value = shared ? s.channel_override(ch, attribute) : engine::ChannelOverrideState::kAutoValue;
            if (engine_.channel_override(ch, attribute) != value) engine_.set_channel_override(ch, attribute, value);
            const engine::ChannelRule rule = shared ? s.channel_rule(ch, attribute) : engine::ChannelRule();
            if (engine_.channel_rule(ch, attribute) != rule) engine_.set_channel_rule(ch, attribute, rule);
        }
    }
}

// review gap step 1): what MIDI In's own engine played and dropped while "Live notes skip the
// song's queue" was off is added to the song's Statistics by the controller. Each key goes to exactly one engine (the
// song's run through the feed, or this one), so nothing is counted twice. Control thread only; `snap` is this engine's.
void LiveInputSession::sample_shared_counts(const engine::PlaybackSnapshot& snap)
{
    const int64_t now[SharedLiveCounts::kFields] = { snap.processed_events, snap.dropped_events, snap.gate_filtered_events,
        snap.musical_limit_rejected_attacks, snap.musical_limit_suppressed_releases, snap.output_rate_rejected_attacks,
        snap.output_rate_suppressed_releases, snap.output_rate_rejected_other_messages };
    const bool shared = !live_skips_queue();
    for (int i = 0; i < SharedLiveCounts::kFields; ++i) {
        const int64_t gained = now[i] >= shared_last_[i] ? now[i] - shared_last_[i] : std::max<int64_t>(0, now[i]);   // lower: a new run
        shared_last_[i] = now[i];
        if (shared) shared_counts_.field[i] += gained;
    }
}

bool LiveInputSession::start_engine_locked(engine::ProcessingMode mode, std::string& error)
{
    std::shared_ptr<LiveEventStore> store = std::make_shared<LiveEventStore>();
    std::shared_ptr<engine::PlaybackSong> song = std::make_shared<engine::PlaybackSong>();
    song->events = models::EventSource(static_cast<const models::EventViewStore*>(store.get()));
    song->live_payloads = store.get();
    song->duration_us = LiveEventStore::kFarFutureMicroseconds;
    song->file_path = "MIDI In";
    song->keep_alive = store;
    engine_failed_.store(0);
    engine::EngineError start_error = engine_.start(song, hub_->live_view(), mode, 0, false, false);
    if (!start_error.ok()) {
        error = start_error.message;
        return false;
    }
    mode_ = mode;
    run_started_with_ = run_settings(engine_, mode);
    run_wanted_ = run_started_with_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        store_ = store;
        origin_stamp_ = engine_.run_start_stamp();
        if (replay_state_) {   // a newly chosen output first gets the controller / instrument state the live playing has set
            replay_state_ = false;
            replay_channel_state_locked();
        }
        for (const Waiting& w : waiting_)
            if (!store_->append(micros_since_origin(w.stamp), w.status, w.data1, w.data2, w.sysex.empty() ? nullptr : w.sysex.data(),
                    w.sysex.size(), w.source))
                lost_at_input_.fetch_add(1);
        waiting_.clear();
        restarting_ = false;
    }
    engine_.notify_source_grown();
    return true;
}

// ---- (step 1.6): the live channel state, kept so that a newly chosen output gets it
void LiveInputSession::note_channel_state_locked(uint8_t status, uint8_t data1, uint8_t data2)
{
    if (status < 0x80 || status >= 0xF0) return;
    ChannelShadow& c = channel_[status & 0x0F];
    switch (status & 0xF0) {
    case 0xB0:
        if (data1 == 121) {   // Reset All Controllers: the controllers (not the program) go back to their defaults
            for (int i = 0; i < 128; ++i) c.cc[i] = -1;
            c.bend = -1;
            c.pressure = -1;
        }
        else if (data1 < 120) c.cc[data1] = data2;
        break;
    case 0xC0: c.program = data1; break;
    case 0xD0: c.pressure = data1; break;
    case 0xE0: c.bend = data1 | (data2 << 7); break;
    default: break;
    }
}

void LiveInputSession::replay_channel_state_locked()
{
    int64_t sent = 0;
    auto put = [&](uint8_t status, int d1, int d2) { if (store_->append(0, status, static_cast<uint8_t>(d1), static_cast<uint8_t>(d2), nullptr, 0, 0)) ++sent; };
    for (int ch = 0; ch < 16; ++ch) {
        const ChannelShadow& c = channel_[static_cast<size_t>(ch)];
        const uint8_t cc = static_cast<uint8_t>(0xB0 | ch);
        if (c.cc[0] >= 0) put(cc, 0, c.cc[0]);        // bank select first (MSB, LSB), then the program
        if (c.cc[32] >= 0) put(cc, 32, c.cc[32]);
        if (c.program >= 0) put(static_cast<uint8_t>(0xC0 | ch), c.program, 0);
        for (int n = 1; n < 120; ++n) {
            if (n == 32 || n == 6 || n == 38 || (n >= 96 && n <= 101)) continue;   // data entry and RPN / NRPN are not replayed (their order matters)
            if (c.cc[n] >= 0) put(cc, n, c.cc[n]);
        }
        if (c.bend >= 0) put(static_cast<uint8_t>(0xE0 | ch), c.bend & 0x7F, (c.bend >> 7) & 0x7F);
        if (c.pressure >= 0) put(static_cast<uint8_t>(0xD0 | ch), c.pressure, 0);
    }
    resent_state_.fetch_add(sent);
}

bool LiveInputSession::start(const std::shared_ptr<platform::MidiOutput>& real, engine::ProcessingMode mode,
    engine::PlaybackEngine& song_engine, const std::vector<std::string>& device_names, std::string& error, bool hold_input)
{
    if (running_) stop();
    if (!real) { error = "No MIDI output is open."; return false; }
    hub_ = std::make_shared<SharedOutputHub>(real);
    received_.store(0); lost_at_input_.store(0); ignored_timing_.store(0); resent_state_.store(0);
    banked_played_ = banked_dropped_ = banked_max_lag_ = 0;
    engine_.reset_statistics();
    copy_settings(song_engine, mode);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        restarting_ = true;
        input_held_ = false;
        waiting_.clear();
        for (ChannelShadow& c : channel_) c = ChannelShadow();
    }
    replay_state_ = false;
    if (!start_engine_locked(mode, error)) { hub_.reset(); return false; }
    if (hold_input) {   // no input device is open yet (maintain_inputs below), so nothing can arrive before this
        std::lock_guard<std::mutex> lock(mutex_);
        restarting_ = true;
        input_held_ = true;
    }
    { std::lock_guard<std::mutex> lock(mutex_); shared_stopped_ = false; }   //
    running_ = true;
    sync_shared_attach(&song_engine);   //
    wanted_.clear();
    for (const std::string& n : device_names)
        if (std::find(wanted_.begin(), wanted_.end(), n) == wanted_.end() && wanted_.size() < static_cast<size_t>(kMaxInputs)) wanted_.push_back(n);
    next_scan_stamp_ = 0;
    maintain_inputs(true);   // a device that is absent or refuses to open does not fail the start: the session keeps trying
    return true;
}

void LiveInputSession::release_input_hold()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!input_held_) return;
        input_held_ = false;
        // An output change meanwhile (bind_output, detach_output) has its own restart, which plays the waiting messages; a live
        // engine that failed to start keeps them waiting, as before.
        if (!restarting_ || !store_ || detached_ || engine_failed_.load() != 0) return;
        for (const Waiting& w : waiting_)
            if (!store_->append(micros_since_origin(w.stamp), w.status, w.data1, w.data2, w.sysex.empty() ? nullptr : w.sysex.data(),
                    w.sysex.size(), w.source))
                lost_at_input_.fetch_add(1);
        waiting_.clear();
        restarting_ = false;
    }
    engine_.notify_source_grown();
}

void LiveInputSession::set_wanted_devices(const std::vector<std::string>& device_names)
{
    if (!running_) return;
    wanted_.clear();
    for (const std::string& n : device_names)
        if (std::find(wanted_.begin(), wanted_.end(), n) == wanted_.end() && wanted_.size() < static_cast<size_t>(kMaxInputs)) wanted_.push_back(n);
    maintain_inputs(true);
}

void LiveInputSession::close_slot(InputSlot& slot)
{
    if (slot.input) {
        slot.input->close();
        slot.input.reset();
    }
}

void LiveInputSession::close_inputs()
{
    for (InputSlot& s : slots_) {
        close_slot(s);
        s.used = false;
        s.name.clear();
        s.detail.clear();
        s.failures = 0;
        s.problem_reported = false;
        s.next_attempt = 0;
        s.lost.store(0);
        s.errors_since_good.store(0);
        s.saw_sensing.store(0);
    }
    std::lock_guard<std::mutex> lock(status_mutex_);
    status_.clear();
}

void LiveInputSession::open_slot(InputSlot& slot, uint32_t deviceId, int tag, int64_t now)
{
    slot.lost.store(0);
    slot.errors_since_good.store(0);
    slot.saw_sensing.store(0);
    slot.last_message_stamp.store(now);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sysex_[static_cast<size_t>(tag)].clear();
    }
    std::unique_ptr<platform::MidiInput> input = env_.create_input ? env_.create_input() : nullptr;
    platform::OutputStatus status = input ? input->open(deviceId, this, tag)
        : platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "No MIDI input is available.");
    if (status.ok()) {
        slot.input = std::move(input);
        slot.state = LiveInputDeviceStatus::State::Listening;
        slot.detail = "Listening.";   // the status text puts the device's name in front of every detail
        slot.failures = 0;
        slot.problem_reported = true;   // later trouble with this device is shown in the status, not as a message box
        return;
    }
    input.reset();
    ++slot.failures;
    // Growing pauses between tries: 1, 2, 4, 8 seconds, then every 10.
    const int64_t pause = slot.failures >= 5 ? 10 : (int64_t(1) << std::min(slot.failures - 1, 3));
    slot.next_attempt = now + pause * frequency_;
    slot.state = LiveInputDeviceStatus::State::Reconnecting;
    std::string reason = status.message;
    const size_t cut = reason.find("\n\n");
    if (cut != std::string::npos) reason.resize(cut);
    // the status text puts the device's name in front, so a message that names it again says "It"
    const std::string named = "The MIDI input \"" + slot.name + "\"";
    if (reason.compare(0, named.size(), named) == 0) reason.replace(0, named.size(), "It");
    if (reason.find("could not be opened") == std::string::npos) reason = "It could not be opened (" + reason + ").";
    else if (reason.back() != '.') reason += '.';
    slot.detail = reason + " Trying again in " + std::to_string(pause) + " s.";
    if (!slot.problem_reported) {   // the first failure at the start is also said in a message; later tries are not
        slot.problem_reported = true;
        std::lock_guard<std::mutex> lock(problem_mutex_);
        problem_ = status.message;
    }
}

// The chosen devices are looked at again about twice a second (and at once when the system reported a change, a driver closed a
// device, it reports repeated errors, or a device that sends active sensing went silent): a device that is gone is closed, a device
// that is back (found again by its name) is opened again, and a failed open is retried with growing pauses.
void LiveInputSession::maintain_inputs(bool force)
{
    if (!running_) return;
    const int64_t now = env_.services->clock().now_ticks();
    bool flagged = force || rescan_now_.exchange(0) != 0 || now >= next_scan_stamp_;
    for (InputSlot& s : slots_) {
        if (!s.used || !s.input) continue;
        if (s.lost.load() != 0 || s.errors_since_good.load() >= 3) flagged = true;
        else if (s.saw_sensing.load() != 0 && now - s.last_message_stamp.load() > frequency_ * 12 / 10) flagged = true;
    }
    if (!flagged) return;
    next_scan_stamp_ = now + frequency_ / 2;

    const std::vector<platform::InputDeviceInfo> present = devices();
    auto count_of = [&present](const std::string& name) { int n = 0; for (const platform::InputDeviceInfo& d : present) if (d.name == name) ++n; return n; };
    auto id_of = [&present](const std::string& name, int ordinal, uint32_t& id) {
        int seen = 0;
        for (const platform::InputDeviceInfo& d : present)
            if (d.name == name) { if (seen++ == ordinal) { id = d.device_id; return true; } }
        return false;
    };
    auto find_slot = [this](const std::string& name, int ordinal) -> int {
        for (int i = 0; i < kMaxInputs; ++i) if (slots_[static_cast<size_t>(i)].used && slots_[static_cast<size_t>(i)].name == name && slots_[static_cast<size_t>(i)].ordinal == ordinal) return i;
        return -1;
    };

    // 1. devices that are no longer wanted
    for (InputSlot& s : slots_) {
        if (!s.used) continue;
        if (std::find(wanted_.begin(), wanted_.end(), s.name) == wanted_.end()) {
            close_slot(s);
            s.used = false;
            s.name.clear();
        }
    }
    // 2. a slot for each wanted device (and for a second device of the same name while it is plugged in)
    for (const std::string& name : wanted_) {
        const int need = std::max(1, count_of(name));
        for (int ord = 0; ord < need; ++ord) {
            if (find_slot(name, ord) >= 0) continue;
            for (InputSlot& s : slots_)
                if (!s.used) {
                    s.used = true; s.name = name; s.ordinal = ord; s.state = LiveInputDeviceStatus::State::NotConnected;
                    s.detail.clear(); s.failures = 0; s.next_attempt = 0; s.problem_reported = false;
                    break;
                }
        }
    }
    // 3. a second device of the same name that is gone and closed needs no slot
    for (InputSlot& s : slots_)
        if (s.used && s.ordinal > 0 && s.ordinal >= count_of(s.name)) { close_slot(s); s.used = false; s.name.clear(); }

    // 4. every slot: close what died, open what can be opened
    for (int i = 0; i < kMaxInputs; ++i) {
        InputSlot& s = slots_[static_cast<size_t>(i)];
        if (!s.used) continue;
        uint32_t id = 0;
        const bool here = id_of(s.name, s.ordinal, id);
        if (s.input) {
            std::string why;
            if (s.lost.exchange(0) != 0) why = "its driver closed it";
            else if (!here) why = "it disappeared from the list of MIDI inputs";
            else if (s.errors_since_good.load() >= 3) why = "its driver reported repeated errors";
            else if (s.saw_sensing.load() != 0 && now - s.last_message_stamp.load() > frequency_ * 12 / 10) why = "it stopped sending its regular signal";
            if (!why.empty()) {
                close_slot(s);
                s.failures = 0;
                s.next_attempt = now;
                s.state = here ? LiveInputDeviceStatus::State::Reconnecting : LiveInputDeviceStatus::State::NotConnected;
                s.detail = s.name + " stopped working (" + why + "). MIDI In opens it again by itself.";
            }
        }
        if (!s.input) {
            if (!here) {
                s.state = LiveInputDeviceStatus::State::NotConnected;
                s.detail = s.name + " is not connected. MIDI In listens to it again as soon as it appears.";
            }
            else if (now >= s.next_attempt) open_slot(s, id, i, now);
        }
    }

    std::vector<LiveInputDeviceStatus> snapshot;
    for (const std::string& name : wanted_)
        for (const InputSlot& s : slots_)
            if (s.used && s.name == name) {
                LiveInputDeviceStatus st;
                st.name = s.ordinal > 0 ? s.name + " (" + std::to_string(s.ordinal + 1) + ")" : s.name;
                st.state = s.state;
                st.detail = s.detail;
                snapshot.push_back(st);
            }
    std::lock_guard<std::mutex> lock(status_mutex_);
    status_.swap(snapshot);
}

std::vector<LiveInputDeviceStatus> LiveInputSession::input_status() const
{
    std::lock_guard<std::mutex> lock(status_mutex_);
    return status_;
}

std::string LiveInputSession::status_summary() const
{
    const std::vector<LiveInputDeviceStatus> s = input_status();
    if (!running_) return std::string();
    if (s.empty()) return "waiting for an input device";
    std::string waiting, retrying;
    int listening = 0;
    for (const LiveInputDeviceStatus& d : s) {
        if (d.state == LiveInputDeviceStatus::State::Listening) ++listening;
        else if (d.state == LiveInputDeviceStatus::State::NotConnected) waiting += (waiting.empty() ? "" : ", ") + d.name;
        else retrying += (retrying.empty() ? "" : ", ") + d.name;
    }
    if (!retrying.empty()) return "reconnecting " + retrying;
    if (!waiting.empty()) return listening > 0 ? "waiting for " + waiting : "waiting for " + waiting + " to be connected";
    return std::string();
}

void LiveInputSession::bank_statistics()
{
    engine::PlaybackSnapshot snap = engine_.snapshot();
    banked_played_ += snap.processed_events;
    banked_dropped_ += format::total_dropped_events(snap);
    banked_max_lag_ = std::max(banked_max_lag_, snap.maximum_lag_microseconds);
    sample_shared_counts(snap);   // the engine stops next; its next run starts from zero
    for (int64_t& last : shared_last_) last = 0;
}

// (review F3): MIDI In is turned off (inputs closed) while the song engine's run may still hold keys in
// its queue. Turning MIDI In off ends the notes it started (help); for keys that went to the song engine, their Note
// Off is queued behind their Note On in the same run, so it can never arrive first. Then (at most about a second, my own
// judgement, so turning MIDI In off never hangs) the run takes them; what a closing run hands back later is not played.
void LiveInputSession::end_shared_notes()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int ch = 0; ch < 16; ++ch)
            for (int key = 0; key < 128; ++key) {
                if (!shared_held_[static_cast<size_t>(ch)][static_cast<size_t>(key)]) continue;
                shared_held_[static_cast<size_t>(ch)][static_cast<size_t>(key)] = false;
                engine::SharedLiveFeed::Item item;
                item.status = static_cast<uint8_t>(0x80 | ch); item.data1 = static_cast<uint8_t>(key); item.data2 = 0;
                feed_->push(std::move(item), true);   // also while a Pause keeps the queue   // refused: the run has ended, and its end silenced what it played
            }
        // (review F3): pedals held down into the run are released the same way, after the Note Offs, so
        // those keys (and the song's own notes on that channel) do not ring on under a held pedal.
        for (int ch = 0; ch < 16; ++ch) {
            for (int bit = 1; bit <= 4; bit <<= 1) {
                if ((shared_pedals_[static_cast<size_t>(ch)] & bit) == 0) continue;
                engine::SharedLiveFeed::Item item;
                item.status = static_cast<uint8_t>(0xB0 | ch);
                item.data1 = static_cast<uint8_t>(bit == 1 ? 64 : bit == 2 ? 66 : 67);
                item.data2 = 0;
                feed_->push(std::move(item), true);
            }
            shared_pedals_[static_cast<size_t>(ch)] = 0;
            own_pedals_[static_cast<size_t>(ch)] = 0;   // MIDI In's own engine ends its notes and pedals itself (stop)
            own_held_[static_cast<size_t>(ch)].fill(false);
        }
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    // a preserved Pause takes nothing until Resume; the queued Note Offs stay behind their Note Ons there
    while (feed_->is_open() && !feed_->is_paused() && feed_->pending_count() != 0 && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    std::lock_guard<std::mutex> lock(mutex_);
    shared_stopped_ = true;
}

void LiveInputSession::stop()
{
    if (shared_engine_ != nullptr) {   // /6: the next run takes no keys; an open run keeps its feed
        shared_engine_->attach_shared_live(nullptr);
        shared_engine_ = nullptr;
    }
    close_inputs();
    end_shared_notes();   // (review F3)
    if (running_ || hub_) {
        { std::lock_guard<std::mutex> lock(mutex_); restarting_ = true; }
        bank_statistics();
        engine_.stop();
        engine_.unload();
        std::lock_guard<std::mutex> lock(mutex_);
        store_.reset();
        waiting_.clear();
    }
    running_ = false;
    detached_ = false;
    hub_.reset();
}

bool LiveInputSession::restart_engine(engine::ProcessingMode mode, engine::PlaybackEngine& song_engine)
{
    { std::lock_guard<std::mutex> lock(mutex_); restarting_ = true; }
    bank_statistics();
    engine_.stop();
    copy_settings(song_engine, mode);
    std::string error;
    if (!start_engine_locked(mode, error)) {
        std::lock_guard<std::mutex> lock(problem_mutex_);
        problem_ = "MIDI In could not restart its playback after a setting changed.\n\nDetails: " + error;
        engine_failed_.store(1);
        return false;
    }
    return true;
}

std::shared_ptr<platform::MidiOutput> LiveInputSession::bind_output(const std::shared_ptr<platform::MidiOutput>& real)
{
    if (!running_ || !real) return real;
    if (detached_ || hub_->real().get() != real.get()) {
        if (!detached_) {
            { std::lock_guard<std::mutex> lock(mutex_); restarting_ = true; }
            bank_statistics();
            engine_.stop();
        }
        detached_ = false;
        hub_ = std::make_shared<SharedOutputHub>(real);
        replay_state_ = true;   // (step 1.6): the new output has not seen the live controllers / instruments: they are sent first
        std::string error;
        if (!start_engine_locked(mode_, error)) {
            std::lock_guard<std::mutex> lock(problem_mutex_);
            problem_ = "MIDI In could not follow the new MIDI output.\n\nDetails: " + error;
            engine_failed_.store(1);
        }
    }
    return hub_->song_view();
}

void LiveInputSession::detach_output()
{
    if (!running_ || detached_) return;
    { std::lock_guard<std::mutex> lock(mutex_); restarting_ = true; }   // arriving MIDI waits (bounded) for the new output
    bank_statistics();
    engine_.stop();
    detached_ = true;
}

const std::shared_ptr<platform::MidiOutput>& LiveInputSession::real_output() const
{
    static const std::shared_ptr<platform::MidiOutput> none;
    return hub_ ? hub_->real() : none;
}

void LiveInputSession::maintain(engine::PlaybackEngine& song_engine, engine::ProcessingMode mode)
{
    if (!running_) return;
    sync_shared_attach(&song_engine);   //
    maintain_inputs(false);   // devices that stopped or came back, even while the output is being changed
    if (detached_) return;   // detached: the output is being changed; bind_output starts the engine
    // DD-629: before the settings are copied, so that the old run never meets a policy only the new one can do.
    if (mode != mode_) { restart_engine(mode, song_engine); return; }
    if (engine_failed_.load() == 0) {
        const RunSettings want = run_settings(song_engine, mode);
        if (want.loop != run_started_with_.loop) { restart_engine(mode, song_engine); return; }
        const auto same = [](const RunSettings& a, const RunSettings& b) { return a.limit == b.limit && a.interval == b.interval; };
        if (!same(want, run_wanted_)) {
            run_wanted_ = want;
            run_wanted_stamp_ = engine_.clock_ticks_now();
        }
        // a restart cuts the sounding keys: once, when a dragged number has stood still for half a second (as the song's)
        else if (!same(want, run_started_with_) && engine_.clock_ticks_now() - run_wanted_stamp_ >= frequency_ / 2) {
            restart_engine(mode, song_engine);
            return;
        }
    }
    copy_settings(song_engine, mode);
    sample_shared_counts(engine_.snapshot());   //
    if (engine_failed_.load() != 0) {
        const int64_t now = engine_.clock_ticks_now();
        if (last_retry_stamp_ == 0 || now - last_retry_stamp_ >= frequency_) {
            last_retry_stamp_ = now;
            if (hub_->real()->is_open()) restart_engine(mode_, song_engine);
        }
        return;
    }
    if (store_ && store_->appended() > LiveEventStore::kCapacity / 2) {
        engine::PlaybackSnapshot snap = engine_.snapshot();
        if (snap.queue_length == 0 && snap.outstanding_events == 0) restart_engine(mode_, song_engine);
    }
}

LiveInputStats LiveInputSession::stats()
{
    LiveInputStats out;
    out.running = running_;
    for (const InputSlot& s : slots_) if (s.used && s.input) ++out.open_devices;
    out.ignored_timing = ignored_timing_.load();
    out.lost_at_input = lost_at_input_.load();
    out.resent_state = resent_state_.load();
    out.received = received_.load() + out.resent_state;   // the re-sent state messages are counted: they are played, so they are received
    if (!running_ && banked_played_ == 0 && banked_dropped_ == 0) return out;
    engine::PlaybackSnapshot snap = running_ ? engine_.snapshot() : engine::PlaybackSnapshot();
    out.played = banked_played_ + snap.processed_events;
    out.dropped = banked_dropped_ + format::total_dropped_events(snap) + out.lost_at_input;
    out.queue_length = snap.queue_length;
    out.current_lag_microseconds = snap.current_lag_microseconds;
    out.maximum_lag_microseconds = std::max(banked_max_lag_, snap.maximum_lag_microseconds);
    return out;
}

std::string LiveInputSession::take_problem()
{
    std::lock_guard<std::mutex> lock(problem_mutex_);
    std::string out;
    out.swap(problem_);
    return out;
}

// ------------------------------------------------------------------ the driver threads

void LiveInputSession::accept(int source, uint8_t status, uint8_t data1, uint8_t data2, const uint8_t* sysex, size_t sysexLength)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const int64_t stamp = env_.services->clock().now_ticks();   // inside the lock: arrival order == index order
        received_.fetch_add(1);
        if (sysex == nullptr) note_channel_state_locked(status, data1, data2);
        else if (sysexLength == 6 && sysex[1] == 0x7E && sysex[3] == 0x09 && (sysex[4] == 0x01 || sysex[4] == 0x03))   // General MIDI reset: the stored state is void
            for (ChannelShadow& c : channel_) c = ChannelShadow();
        const unsigned kind = status & 0xF0u;
        // a release of a key or pedal whose press the song's run took; it is taken even while a Pause
        // keeps the run's queue, so it never overtakes its press (sounding at once while the press waits for Resume).
        const size_t ch = status & 0x0Fu;
        bool release = false;
        bool ownRelease = false;   // the press went to MIDI In's own engine: so does its release
        bool both = false;         // into the run's queue and also on MIDI In's own engine
        const int pedalBit = pedal_bit(status, data1);
        if (sysex == nullptr && (kind == 0x80 || (kind == 0x90 && data2 == 0)) && data1 < 128) {
            const bool sharedBit = shared_held_[ch][data1];
            const bool ownBit = own_held_[ch][data1];
            shared_held_[ch][data1] = false;   // released, whichever path it takes
            own_held_[ch][data1] = false;
            release = sharedBit;
            ownRelease = !sharedBit && ownBit;
            both = sharedBit && ownBit;
        }
        if (sysex == nullptr && pedalBit != 0) {
            // (review F2, F4): while a Pause keeps the run's queue, every change of a pedal goes to both
            // engines: into the queue (taken as a release is, so it follows the run's earlier pedal messages and holds
            // after Resume) and at once on MIDI In's own engine, where the keys pressed during the Pause sound. A pedal
            // that is down on both engines is released on both, so no key rings on on either.
            const bool sharedBit = (shared_pedals_[ch] & pedalBit) != 0;
            const bool ownBit = (own_pedals_[ch] & pedalBit) != 0;
            if (data2 < 64) {
                shared_pedals_[ch] = static_cast<uint8_t>(shared_pedals_[ch] & ~pedalBit);
                own_pedals_[ch] = static_cast<uint8_t>(own_pedals_[ch] & ~pedalBit);
            }
            if (feed_->is_open() && feed_->is_paused()) { release = true; both = true; ownRelease = false; }
            else if (data2 < 64) {
                release = sharedBit;
                ownRelease = !sharedBit && ownBit;
                both = sharedBit && ownBit;
            }
        }
        // the song engine's run takes it while it plays. (review F2): a run that is open
        // keeps taking keys after the box is ticked, until it ends (Play, Seek, Pause, Stop, the song's end), so a release
        // never overtakes its note on another engine; the box takes effect at the next run, in both directions.
        if (!ownRelease && (!live_skips_queue() || feed_->is_open())) {
            engine::SharedLiveFeed::Item item;
            item.status = status; item.data1 = data1; item.data2 = data2; item.source = source;
            if (sysex != nullptr) item.sysex.assign(sysex, sysex + sysexLength);
            const engine::SharedLiveFeed::Push pushed = feed_->push(std::move(item), release);
            if (pushed == engine::SharedLiveFeed::Push::Accepted) {
                if (sysex == nullptr && kind == 0x90 && data2 != 0 && data1 < 128) shared_held_[ch][data1] = true;
                if (sysex == nullptr && pedalBit != 0 && data2 >= 64)
                    shared_pedals_[ch] = static_cast<uint8_t>(shared_pedals_[ch] | pedalBit);
                if (!both) return;
            }
            else if (pushed == engine::SharedLiveFeed::Push::Full) { lost_at_input_.fetch_add(1); if (!both) return; }
        }
        if (sysex == nullptr && kind == 0x90 && data2 != 0 && data1 < 128) {
            own_held_[ch][data1] = true;
            // (review F4): a pedal held down into the run before a Pause also holds this key, pressed
            // during the Pause on MIDI In's own engine: that engine gets the pedal's current value first.
            const uint8_t missing = static_cast<uint8_t>(shared_pedals_[ch] & ~own_pedals_[ch]);
            if (missing != 0 && feed_->is_open() && feed_->is_paused())
                for (int bit = 1; bit <= 4; bit <<= 1) {
                    if ((missing & bit) == 0) continue;
                    const int controller = bit == 1 ? 64 : bit == 2 ? 66 : 67;
                    const int16_t value = channel_[ch].cc[controller];
                    if (!play_own_locked(stamp, source, static_cast<uint8_t>(0xB0u | ch), static_cast<uint8_t>(controller),
                            static_cast<uint8_t>(value >= 64 ? value : 127), nullptr, 0))
                        return;
                    own_pedals_[ch] = static_cast<uint8_t>(own_pedals_[ch] | bit);
                }
        }
        if (sysex == nullptr && pedalBit != 0 && data2 >= 64)
            own_pedals_[ch] = static_cast<uint8_t>(own_pedals_[ch] | pedalBit);
        if (!play_own_locked(stamp, source, status, data1, data2, sysex, sysexLength)) return;
    }
    engine_.notify_source_grown();
}

void LiveInputSession::on_short_message(int source, uint32_t packed)
{
    const uint8_t status = static_cast<uint8_t>(packed & 0xFF);
    if (status < 0x80 || status == 0xF0 || status == 0xF7) return;
    if (source >= 0 && source < kMaxInputs) {   // a sign of life (also active sensing, which is otherwise filtered out)
        InputSlot& slot = slots_[static_cast<size_t>(source)];
        slot.last_message_stamp.store(env_.services->clock().now_ticks());
        slot.errors_since_good.store(0);
        if (status == 0xFE) slot.saw_sensing.store(1);
    }
    if ((status == 0xF8 || status == 0xFE) && filter_timing_.load() != 0) { ignored_timing_.fetch_add(1); return; }
    accept(source, status, static_cast<uint8_t>((packed >> 8) & 0x7F), static_cast<uint8_t>((packed >> 16) & 0x7F), nullptr, 0);
}

void LiveInputSession::on_long_data(int source, const uint8_t* data, size_t length)
{
    if (source < 0 || source >= 16 || length == 0) return;
    slots_[static_cast<size_t>(source)].last_message_stamp.store(env_.services->clock().now_ticks());
    slots_[static_cast<size_t>(source)].errors_since_good.store(0);
    std::vector<uint8_t>& buffer = sysex_[static_cast<size_t>(source)];
    if (data[0] == 0xF0) buffer.clear();
    else if (buffer.empty()) { lost_at_input_.fetch_add(1); return; }   // the start of this message was lost
    if (buffer.size() + length > (1u << 20)) { buffer.clear(); lost_at_input_.fetch_add(1); return; }
    try { buffer.insert(buffer.end(), data, data + length); }
    catch (const std::bad_alloc&) { buffer.clear(); lost_at_input_.fetch_add(1); return; }   // else the rest was joined on without this piece
    if (buffer.back() == 0xF7) {
        accept(source, 0xF0, 0, 0, buffer.data(), buffer.size());
        buffer.clear();
    }
}

void LiveInputSession::on_input_error(int source)
{
    lost_at_input_.fetch_add(1);
    received_.fetch_add(1);
    if (source >= 0 && source < kMaxInputs) slots_[static_cast<size_t>(source)].errors_since_good.fetch_add(1);   // three in a row: reopen
}

void LiveInputSession::on_input_lost(int source, const std::string&)
{
    // not a message box and not the end of this input: maintain_inputs closes the device and opens it again (by itself, when
    // it is back), and the status says so.
    if (source >= 0 && source < kMaxInputs) slots_[static_cast<size_t>(source)].lost.store(1);
}

} // namespace app
} // namespace midibn

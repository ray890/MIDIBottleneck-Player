// Port of the non-presentation logic of v1 MainForm.cs (see player_controller.h).
// Section comments name the MainForm member each function corresponds to.
#include "midibn/app/player_controller.h"

#include "midibn/app/common_values.h"
#include "midibn/app/ui_mappings.h"
#include "midibn/format/display_format.h"
#include "midibn/null_output.h"
#include "midibn/synth_event_buffer.h"
#include "midibn/user_messages.h"
#include "midibn/zip_archive.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <thread>
#include <utility>

namespace midibn {
namespace app {

// R1: what the Direct WinMM check has answered, per WinMM device id, for this session. Shared with the worker threads
// that run the check (they may outlive the controller, so they hold their own reference).
struct PlayerController::DirectProbeState {
    std::mutex mutex;
    struct Entry { bool done = false; bool usable = true; std::string reason; };
    std::map<uint32_t, Entry> entries;
    std::atomic<int> changed{ 0 };
    uint64_t generation = 0;   // raised when the answers are cleared; a worker that started in an older generation drops its answer
};

using engine::OverflowPolicy;
using engine::PlaybackSnapshot;
using engine::PlaybackState;
using engine::ProcessingMode;
using models::ServiceDurationMode;

namespace {

// Play's refusal of an overflow policy the forward-only queue cannot do, shared by Play and the changes
// during playback that would lead to it.
const char kForwardQueuePolicyTitle[] = "This Overflow choice needs a slowdown";
const char kForwardQueuePolicyText[] = "With \"Apply queue limit without slowdown\" this choice cannot work, because it would take back MIDI already sent. Choose Drop incoming complete notes or Drop newest events, or untick \"Apply queue limit without slowdown\" in the window menu.";

bool policy_takes_back_sent_midi(OverflowPolicy policy)
{
    return policy == OverflowPolicy::DropOldest || policy == OverflowPolicy::DropOldestCompleteNote ||
        policy == OverflowPolicy::DropBackgroundNotes || policy == OverflowPolicy::ClearBufferAndCatchUp;
}

// a file left with no events opens for its details; working text.

const char kWorkerTimeoutType[] = "PlaybackWorkerTimeoutException";

bool is_timeout(const engine::EngineError& error) { return error.type == kWorkerTimeoutType; }

std::string file_name_of(const std::string& path)
{
    size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// a track name as UTF-8 (a lone surrogate becomes U+FFFD).
std::string utf8_of(const std::u16string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t c = text[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (text[++i] - 0xDC00u);
        else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        if (c < 0x80) out += static_cast<char>(c);
        else {
            const int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
            static const unsigned kLead[] = { 0, 0xC0, 0xE0, 0xF0 };
            out += static_cast<char>(kLead[more] | (c >> (6 * more)));
            for (int k = more - 1; k >= 0; --k) out += static_cast<char>(0x80 | ((c >> (6 * k)) & 0x3F));
        }
    }
    return out;
}

// a ZIP file's names are bytes in whatever encoding its maker used; a menu's text must be UTF-8 (GTK). Every byte that
// is not part of a UTF-8 character becomes U+FFFD, as Windows and the Android bridge show it.
std::string valid_utf8(const std::string& text)
{
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const unsigned lead = static_cast<unsigned char>(text[i]);
        const size_t more = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : (lead & 0xF8) == 0xF0 ? 3 : 4;
        static const uint32_t kLeast[] = { 0, 0x80, 0x800, 0x10000 };
        bool ok = more < 4 && i + more < text.size();
        uint32_t c = more == 0 ? lead : lead & (0x3Fu >> more);
        for (size_t k = 1; ok && k <= more; ++k) {
            const unsigned next = static_cast<unsigned char>(text[i + k]);
            ok = (next & 0xC0) == 0x80;
            c = (c << 6) | (next & 0x3F);
        }
        ok = ok && c >= kLeast[more] && c <= 0x10FFFF && (c < 0xD800 || c >= 0xE000);
        if (ok) out.append(text, i, more + 1); else out += "\xEF\xBF\xBD";
        i += ok ? more + 1 : 1;
    }
    return out;
}

// what the songs of a format 2 file are called: the track name, else "Song 2" (its place among them); names that
// several share, or that are another's "Song 2", get their place too, so every line of the list is different.
std::vector<std::string> sequence_names(const std::vector<SequenceInfo>& sequences)
{
    std::vector<std::string> names;
    for (size_t i = 0; i < sequences.size(); ++i) {
        const std::string name = utf8_of(sequences[i].name);
        names.push_back(name.empty() ? "Song " + std::to_string(i + 1) : name);
    }
    std::map<std::string, int> shared;   // counted once: a file can hold 65,535 songs, and this runs on the window's thread
    for (const std::string& name : names) ++shared[name];
    std::vector<std::string> result = names;
    for (size_t i = 0; i < names.size(); ++i)
        if (!sequences[i].name.empty() && shared[names[i]] > 1)
            result[i] += " (song " + std::to_string(i + 1) + ")";
    return result;
}

const char kThinSlash[] = "\xE2\x80\x89/\xE2\x80\x89";   // U+2009 / U+2009

} // namespace

// ------------------------------------------------------------------ load job

struct PlayerController::LoadJob : public LoadMonitor {
    int generation = 0;
    std::string path;
    std::string zip_member;                       // the MIDI file to open inside a ZIP file (empty: the largest)
    std::vector<zip::MidiMember> zip_members;     // result: the ZIP file's MIDI files (empty: not a ZIP file)
    int zip_member_index = -1;                    // on starting: zip_member's index if known; result: that of the one opened
    int sequence = -1;                            // LoadFlowOptions::sequence
    std::mutex mutex;
    std::condition_variable condition;
    // Optional replacement for the condition variable (PlayerEnvironment::create_answer_event): the toolchain's condition
    // variable is suspected of hanging the loader on Windows 98 at the first large-file question.
    std::unique_ptr<platform::WakeEvent> answer_event;
    LoadProgress latest;
    bool have_progress = false;
    std::atomic<bool> cancelled{ false };
    // large-file decision handshake
    bool decision_pending = false;
    bool decision_answered = false;
    bool decision_accepted = false;
    PreflightCounts counts;
    MemoryProjection projection;
    // result
    std::atomic<bool> done{ false };
    LoadFlowResult result = LoadFlowResult::Failed;
    LoadError error;
    std::shared_ptr<Song> song;
    std::unique_ptr<platform::Thread> thread;

    void progress(const LoadProgress& value) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        latest = value;
        have_progress = true;
    }
    bool cancellation_requested() override { return cancelled.load(); }

    bool ask(const PreflightCounts& c, const MemoryProjection& p, const std::function<void()>& wake)
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (cancelled.load()) return false;
        counts = c;
        projection = p;
        decision_pending = true;
        decision_answered = false;
        lock.unlock();
        if (wake) wake();
        lock.lock();
        if (answer_event) {
            while (!decision_answered && !cancelled.load()) {
                lock.unlock();
                answer_event->wait(100);
                lock.lock();
            }
        }
        else while (!decision_answered && !cancelled.load()) condition.wait(lock);
        decision_pending = false;
        return decision_answered && decision_accepted && !cancelled.load();
    }
};

// ------------------------------------------------------------------ construction

PlayerController::PlayerController(const PlayerEnvironment& environment)
    : env_(environment), engine_(environment.services)
{
    engine_.set_simulate_slowdown(false);
    engine_.set_apply_queue_limit_without_slowdown(false);
    engine_.set_chase_midi_state_on_play_seek(true);
    engine_.set_preserve_playback_queue_on_pause_seek(false);
    engine_.set_output_paced_timeline(false);
    engine_.set_output_paced_allowance_microseconds(output_paced_allowance_us_);   // the engine itself starts at 0 (None); the player starts at 5 ms
    engine_.set_scale_note_interval_by_traffic(false);
    engine_.set_interval_polyphony_limit_enabled(false);
    engine_.set_interval_polyphony_limit(engine::EngineCore::kDefaultIntervalPolyphonyLimit);

    if (env_.has_initial_settings && !env_.initial_settings.output_name.empty()) {
        pending_output_name_ = env_.initial_settings.output_name;
        remembered_output_name_ = pending_output_name_;
    }
    if (env_.has_initial_settings) live_ticked_names_ = env_.initial_settings.midi_in_names;   // MIDI In devices (never "on")
    null_ = std::make_shared<platform::NoneMidiOutput>();   // the player's "None" takes send groups
    if (env_.create_winmm) winmm_ = env_.create_winmm();
    if (env_.create_kdmapi) kdmapi_ = env_.create_kdmapi();
    if (env_.create_winmm_direct) direct_ = env_.create_winmm_direct();
    probe_ = std::make_shared<DirectProbeState>();
    output_items_.push_back(platform::NullMidiOutput::display_name());
    devices_ready_ = false;
    if (!env_.defer_device_listing) ensure_devices();

    // BuildProcessingGroup initial control values.
    queue_check_ = false;
    queue_value_.value = engine::EngineCore::kDefaultQueueLengthLimit;
    queue_value_.minimum = 1;
    queue_value_.maximum = 1000000;
    queue_value_.increment = 100;
    queue_check_tooltip_ = "Turns the limit on how many events may wait in the queue on or off.";
    queue_value_tooltip_ =
        "Sets how many events may wait in the queue.\r\nClick to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for single events; Up and Down change it by 100. A change while a song plays never drops events that are already waiting.";
    queue_value_name_ = "Queue length limit";
    events_label_ = "events";
    populate_overflow_policies(false, OverflowPolicy::DropNewest);
    overflow_tooltip_ = "A change while a song plays counts from the next time the queue is full.";
    processing_value_.value = 0;
    processing_value_.minimum = 0;
    processing_value_.maximum = 1000000;
    processing_value_.increment = 1;
    processing_name_ = "Processing time per event";

    apply_processing_microseconds(100, false);   // SetProcessingMicroseconds(100)
    configure_service_controls();

    // each handler runs under callback_guard_ and does nothing once this object is going (the engine and its
    // reset threads can outlive it, and a handler copied just before the destructor cleared it may still be called).
    std::shared_ptr<CallbackGuard> guard = callback_guard_;
    engine_.set_playback_ended_handler([this, guard]() {
        std::lock_guard<std::mutex> alive(guard->mutex);
        if (!guard->alive) return;
        ended_flag_.store(1);
        if (env_.wake_ui) env_.wake_ui();
    });
    // a background final reset has finished: pump() starts a Play that waited for it and does waiting closes.
    engine_.set_final_reset_finished_handler([this, guard]() {
        std::lock_guard<std::mutex> alive(guard->mutex);
        if (!guard->alive) return;
        if (env_.wake_ui) env_.wake_ui();
    });
    engine_.set_playback_failed_handler([this, guard](const engine::EngineError& error) {
        std::lock_guard<std::mutex> alive(guard->mutex);
        if (!guard->alive) return;
        {
            std::lock_guard<std::mutex> lock(event_mutex_);
            failures_.push_back(error);
        }
        if (env_.wake_ui) env_.wake_ui();
    });
    engine_.set_channel_control_failure_detail_handler([this, guard](int channel, ChannelAttribute attribute, bool isEnableRequest,
        const engine::EngineError& error) {
        std::lock_guard<std::mutex> alive(guard->mutex);
        if (!guard->alive) return;
        {
            std::lock_guard<std::mutex> lock(channel_failure_mutex_);
            ChannelControlFailure failure;
            failure.channel = channel;
            failure.attribute = attribute;
            failure.is_mute = isEnableRequest;
            failure.message = error.message.empty() ? error.type : error.message;
            if (channel_failures_.size() >= 64) channel_failures_.erase(channel_failures_.begin());
            channel_failures_.push_back(failure);
        }
        if (env_.wake_ui) env_.wake_ui();
    });
    if (env_.has_initial_settings) {
        // Remembered settings (Step 4). Nothing is playing, so every toggle is allowed. The queue-by-age option is set
        // first because "apply without slowdown" switches it off again.
        const RememberedSettings& s = env_.initial_settings;
        kdmapi_checked_ = s.kdmapi;
        if (s.direct_winmm) direct_checked_ = true;
        if (chase_midi_state_ != s.chase_midi_state) toggle_state_chase();
        set_live_skips_queue(s.live_skips_queue);
        if (preserve_queue_ != s.preserve_queue) toggle_preserve_pause_seek();
        if (output_paced_ != s.output_paced) toggle_output_paced_timeline();
        set_output_paced_allowance_us(s.output_paced_allowance_us);
        if (scale_note_interval_ != s.scale_note_interval) toggle_scale_note_interval_by_traffic();
        if (queue_age_limit_enabled_ != s.queue_age_limit) toggle_queue_age_limit();
        if (apply_queue_limit_without_slowdown_ != s.apply_queue_limit && !s.queue_age_limit) toggle_apply_queue_limit_without_slowdown();
        effective_speed_.set_window(s.speed_window_us);
    }
    refresh();
    constructed_ = true;
}

RememberedSettings PlayerController::remembered_settings() const
{
    RememberedSettings s;
    s.output_name = remembered_output_name_;
    s.midi_in_names = live_ticked_names_;
    s.live_skips_queue = live_skips_queue_;
    s.kdmapi = kdmapi_checked_;
    s.direct_winmm = direct_checked_;
    s.chase_midi_state = chase_midi_state_;
    s.preserve_queue = preserve_queue_;
    s.output_paced = output_paced_;
    s.output_paced_allowance_us = output_paced_allowance_us_;
    s.apply_queue_limit = apply_queue_limit_without_slowdown_;
    s.queue_age_limit = queue_age_limit_enabled_;
    s.scale_note_interval = scale_note_interval_;
    s.speed_window_us = effective_speed_.window_microseconds();
    return s;
}

void PlayerController::set_settings_note(const std::string& text, const std::string& detail)
{
    settings_note_ = text;
    settings_note_detail_ = detail;
}

void PlayerController::show_notice(const std::string& text, const std::string& detail)
{
    notice_ = text;
    notice_detail_ = detail;
    notice_at_us_ = clock_microseconds();
}

// Lists the output devices once (DD-057: the constructor, or the first moment the list is needed).
void PlayerController::ensure_devices() const
{
    if (devices_ready_) return;
    devices_ready_ = true;
    if (env_.list_devices) devices_ = env_.list_devices();
    output_items_.clear();
    output_items_.push_back(platform::NullMidiOutput::display_name());
    for (size_t i = 0; i < devices_.size(); ++i) output_items_.push_back(devices_[i].name);
    // v1 DefaultOutputSelectionIndex: the first real Windows device if any, else None.
    // Linux lists "Midi Through" first, which passes messages on to nobody: silence and no error. The first entry
    // that can sound is taken; None when there is none. A remembered one (below) or a chosen one stays.
    output_index_ = 0;
    for (size_t i = 0; i < devices_.size() && output_index_ == 0; ++i)
        if (!devices_[i].passes_on_only) output_index_ = static_cast<int>(i) + 1;
    if (!pending_output_name_.empty()) {   // the remembered output, only if that device is still there
        for (size_t i = 0; i < output_items_.size(); ++i)
            if (output_items_[i] == pending_output_name_) { output_index_ = static_cast<int>(i); break; }
        pending_output_name_.clear();
    }
    start_direct_probe();   // R1: the initial selection
}

// R1: decides whether Direct mode can be used for the selected device, when the selection changes. The MIDI Mapper needs
// no driver call. Anything else is asked of the environment on a worker thread (a driver can block); until the answer
// arrives the box stays enabled. One answer per device for the session.
void PlayerController::start_direct_probe() const
{
    if (!direct_ || !probe_ || output_index_ <= 0 || static_cast<size_t>(output_index_ - 1) >= devices_.size()) return;
    const uint32_t id = devices_[static_cast<size_t>(output_index_ - 1)].device_id;
    if (id == 0xFFFFFFFFu) return;   // the Mapper is decided in direct_known_unusable
    if (!env_.probe_direct || !env_.services) return;
    {
        std::lock_guard<std::mutex> lock(probe_->mutex);
        if (probe_->entries.find(id) != probe_->entries.end()) return;
        probe_->entries[id] = DirectProbeState::Entry();
    }
    std::shared_ptr<DirectProbeState> state = probe_;
    std::function<DirectProbeResult(uint32_t)> probe = env_.probe_direct;
    std::function<void()> wake = env_.wake_ui;
    platform::PlatformError threadError;
    uint64_t generation;
    { std::lock_guard<std::mutex> lock(probe_->mutex); generation = probe_->generation; }
    std::unique_ptr<platform::Thread> thread = env_.services->start_thread([state, probe, wake, id, generation]() {
        DirectProbeResult result = probe(id);
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->generation != generation) return;   // the device numbers moved meanwhile: this answer is for an old number
            std::map<uint32_t, DirectProbeState::Entry>::iterator found = state->entries.find(id);
            if (found == state->entries.end()) return;
            DirectProbeState::Entry& entry = found->second;
            entry.done = true;
            entry.usable = result.usable;
            entry.reason = result.reason;
        }
        state->changed.store(1);
        if (wake) wake();
    }, platform::ThreadPriority::Normal, "Direct WinMM check", threadError);
    if (thread) thread->detach();
    else {
        std::lock_guard<std::mutex> lock(probe_->mutex);
        probe_->entries.erase(id);   // no answer: the first Play decides, as before
    }
}

// Lists the output devices again while stopped (a USB device was plugged in or removed). The loaded file and every option stay.
// The selection stays on the same device (found by name); when that device is gone the output becomes None and a warning says so.
// None stays None. Not while a song is playing or paused: the open output belongs to the old list.
void PlayerController::refresh_devices()
{
    if (!devices_ready_) {
        ensure_devices();   // the first listing is the fresh one; there is no earlier selection to keep
        refresh();
        return;
    }
    const PlaybackState state = engine_.state();
    if (env_.quiet_output_removal && output_index_ == 0 && (state == PlaybackState::Playing || state == PlaybackState::Paused)) {
        // Android: playing on None (for example after an unplug): nothing of the list is in use, so it can be read
        // now and a device that came back is found. The selection stays None; the front end switches to the device itself.
        std::vector<platform::OutputDeviceInfo> listed;
        if (env_.list_devices) listed = env_.list_devices();
        devices_ = listed;
        output_items_.clear();
        output_items_.push_back(platform::NullMidiOutput::display_name());
        for (size_t i = 0; i < devices_.size(); ++i) output_items_.push_back(devices_[i].name);
        refresh();
        return;
    }
    if (state == PlaybackState::Playing || state == PlaybackState::Paused || engine_.has_live_worker()) {
        message(UiMessage::Information, "Stop playback first", "The list of MIDI outputs can be read again only while playback is stopped.");
        return;
    }
    const bool hadDevice = output_index_ > 0 && static_cast<size_t>(output_index_) < output_items_.size();
    const std::string previousName = hadDevice ? output_items_[static_cast<size_t>(output_index_)] : std::string();
    const int previousIndex = output_index_;
    int previousOrdinal0 = 0;   // its place among devices of that name
    for (int i = 0; hadDevice && i < output_index_ - 1 && static_cast<size_t>(i) < devices_.size(); ++i)
        if (devices_[static_cast<size_t>(i)].name == previousName) ++previousOrdinal0;
    std::vector<platform::OutputDeviceInfo> listed;
    if (env_.list_devices) listed = env_.list_devices();
    devices_ = listed;
    output_items_.clear();
    output_items_.push_back(platform::NullMidiOutput::display_name());
    for (size_t i = 0; i < devices_.size(); ++i) output_items_.push_back(devices_[i].name);
    bool vanished = false;
    if (hadDevice) {
        int found = 0;
        for (size_t i = 0; i < devices_.size() && found == 0; ++i)
            if (devices_[i].name == previousName) found = static_cast<int>(i) + 1;
        // of several outputs with the same name, the one at the same place among them (as devices_changed)
        for (size_t i = 0, seen = 0; i < devices_.size(); ++i)
            if (devices_[i].name == previousName && static_cast<int>(seen++) == previousOrdinal0) { found = static_cast<int>(i) + 1; break; }
        output_index_ = found;
        vanished = found == 0;
    }
    else if (output_index_ >= static_cast<int>(output_items_.size())) output_index_ = 0;
    // The device numbers may have changed: forget the old Direct mode answers and ask again for the selection.
    direct_outcome_ = DirectOutcome::NotTried;
    direct_outcome_device_ = -1;
    if (probe_) {
        std::lock_guard<std::mutex> lock(probe_->mutex);
        probe_->entries.clear();
        ++probe_->generation;
    }
    start_direct_probe();
    if (vanished && env_.show_unplugged_placeholder) { awaited_device_ = previousName; awaited_ordinal_ = previousOrdinal0; }   //
    else if (vanished && !env_.quiet_output_removal) {
        message(UiMessage::Warning, "MIDI output removed",
            "The MIDI output \"" + previousName + "\" is no longer available. The output is now None, which plays no sound. Choose another output in the list.");
    }
    if (output_index_ != previousIndex) output_setting_changed();   // stopped: closes the output that was kept open
    refresh();
}

// devices were plugged in or unplugged (Windows: WM_DEVICECHANGE). Reads the output list again in
// every state, also while playing. The selection stays on the same device (its name and its place among devices of that name).
// The open output is never closed or opened again here; the Direct answers belong to the old device numbers and are asked again.
// A selected device that vanished: while stopped, as refresh_devices (None and a warning); while playing or paused the open output
// is not touched, so the vanished device stays in the list at the end (the output is still open) until the next Stop or output change.
void PlayerController::devices_changed()
{
    if (!devices_ready_) {
        ensure_devices();
        refresh();
        return;
    }
    const PlaybackState state = engine_.state();
    const bool inUse = state == PlaybackState::Playing || state == PlaybackState::Paused || engine_.has_live_worker();
    const bool hadDevice = output_index_ > 0 && static_cast<size_t>(output_index_ - 1) < devices_.size();
    platform::OutputDeviceInfo previous;
    std::string previousName;
    int previousOrdinal = 0;
    if (hadDevice) {
        previous = devices_[static_cast<size_t>(output_index_ - 1)];
        previousName = previous.name;
        for (int i = 0; i < output_index_ - 1; ++i)
            if (devices_[static_cast<size_t>(i)].name == previousName) ++previousOrdinal;
    }
    const int previousIndex = output_index_;
    const auto started = std::chrono::steady_clock::now();
    std::vector<platform::OutputDeviceInfo> listed;
    if (env_.list_devices) listed = env_.list_devices();
    last_listing_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (last_listing_ms_ > max_listing_ms_) max_listing_ms_ = last_listing_ms_;
    ++listing_count_;
    if (!awaited_device_.empty() && !hadDevice) {   // the unplugged device is listed again (name + place among that name): select it by itself
        int back = 0;
        int seenAgain = 0;
        for (size_t i = 0; i < listed.size() && back == 0; ++i)
            if (listed[i].name == awaited_device_ && seenAgain++ == awaited_ordinal_) back = static_cast<int>(i) + 1;
        if (back > 0) {
            devices_ = listed;
            output_items_.clear();
            output_items_.push_back(platform::NullMidiOutput::display_name());
            for (size_t i = 0; i < devices_.size(); ++i) output_items_.push_back(devices_[i].name);
            output_index_ = back;
            awaited_device_.clear();
            gone_seen_ = false;
            direct_outcome_ = DirectOutcome::NotTried;
            direct_outcome_device_ = -1;
            if (probe_) {
                std::lock_guard<std::mutex> lock(probe_->mutex);
                probe_->entries.clear();
                ++probe_->generation;
            }
            start_direct_probe();
            output_setting_changed();   // playing or paused: the live output change (baseline and chase before any song event); stopped: the next Play uses it
            refresh();
            return;
        }
    }
    int found = 0;
    if (hadDevice) {
        int seen = 0;
        for (size_t i = 0; i < listed.size() && found == 0; ++i)
            if (listed[i].name == previousName && seen++ == previousOrdinal) found = static_cast<int>(i) + 1;
    }
    const bool vanished = hadDevice && found == 0;
    if (hadDevice) gone_seen_ = vanished;   // sticky until the device is seen again or another output is picked
    if (vanished && inUse) {
        listed.push_back(previous);   // still open: it stays selectable (and named) until playback stops
        found = static_cast<int>(listed.size());
    }
    devices_ = listed;
    output_items_.clear();
    output_items_.push_back(platform::NullMidiOutput::display_name());
    for (size_t i = 0; i < devices_.size(); ++i) output_items_.push_back(devices_[i].name);
    if (hadDevice) output_index_ = found;
    else if (output_index_ >= static_cast<int>(output_items_.size())) output_index_ = 0;
    if (direct_outcome_device_ >= 0) direct_outcome_device_ = direct_outcome_device_ == previousIndex ? output_index_ : -1;
    if (probe_) {   // the numbers may have moved: forget the answers (a late one for an old number is dropped) and ask again
        std::lock_guard<std::mutex> lock(probe_->mutex);
        probe_->entries.clear();
        ++probe_->generation;
    }
    start_direct_probe();
    if (vanished && !inUse && env_.show_unplugged_placeholder) {
        awaited_device_ = previousName;   // the placeholder, no warning; the saved setting keeps the name
        awaited_ordinal_ = previousOrdinal;
        output_setting_changed();
    }
    else if (vanished && !inUse) {
        if (!env_.quiet_output_removal)
            message(UiMessage::Warning, "MIDI output removed",
                "The MIDI output \"" + previousName + "\" is no longer available. The output is now None, which plays no sound. Choose another output in the list.");
        output_setting_changed();   // stopped: closes the output that was kept open
    }
    refresh();
}

bool PlayerController::selected_output_is_gone()
{
    if (output_index_ <= 0 || static_cast<size_t>(output_index_ - 1) >= devices_.size()) return false;
    if (gone_seen_) return true;
    const std::string name = devices_[static_cast<size_t>(output_index_ - 1)].name;
    int ordinal = 0;
    for (int i = 0; i < output_index_ - 1; ++i)
        if (devices_[static_cast<size_t>(i)].name == name) ++ordinal;
    if (!env_.list_devices) return false;
    for (int attempt = 0; attempt < 9; ++attempt) {   // Windows may take a moment to drop the device from its list: up to 400 ms
        if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const std::vector<platform::OutputDeviceInfo> listed = env_.list_devices();
        int seen = 0;
        bool present = false;
        for (size_t i = 0; i < listed.size() && !present; ++i)
            if (listed[i].name == name && seen++ == ordinal) present = true;
        if (!present) return true;
    }
    return false;
}

void PlayerController::forget_direct_checks()
{
    if (!probe_) return;
    {
        std::lock_guard<std::mutex> lock(probe_->mutex);
        probe_->entries.clear();
        ++probe_->generation;
    }
    start_direct_probe();
}

bool PlayerController::direct_check_pending() const
{
    if (!probe_ || output_index_ <= 0 || static_cast<size_t>(output_index_ - 1) >= devices_.size()) return false;
    std::lock_guard<std::mutex> lock(probe_->mutex);
    std::map<uint32_t, DirectProbeState::Entry>::const_iterator it = probe_->entries.find(devices_[static_cast<size_t>(output_index_ - 1)].device_id);
    return it != probe_->entries.end() && !it->second.done;
}

bool PlayerController::direct_known_unusable(std::string& reason) const
{
    if (output_index_ <= 0 || static_cast<size_t>(output_index_ - 1) >= devices_.size() || !probe_) return false;
    const uint32_t id = devices_[static_cast<size_t>(output_index_ - 1)].device_id;
    if (id == 0xFFFFFFFFu) {
        reason = "This is the MIDI Mapper, which Windows routes to another device";
        return true;
    }
    std::lock_guard<std::mutex> lock(probe_->mutex);
    std::map<uint32_t, DirectProbeState::Entry>::const_iterator it = probe_->entries.find(id);
    if (it == probe_->entries.end() || !it->second.done || it->second.usable) return false;
    reason = it->second.reason;
    return true;
}

std::vector<ChannelControlFailure> PlayerController::take_channel_control_failures()
{
    std::vector<ChannelControlFailure> out;
    std::lock_guard<std::mutex> lock(channel_failure_mutex_);
    out.swap(channel_failures_);
    return out;
}

std::string PlayerController::no_song_message() const
{
    if (loading_) return "Loading new MIDI\xE2\x80\xA6";
    if (no_song_reason_ == 1) return "MIDI loading cancelled. No MIDI file is loaded.";
    if (no_song_reason_ == 2) return "MIDI loading failed. No MIDI file is loaded.";
    return "No MIDI file is loaded.";
}

PlayerController::~PlayerController()
{
    {   // waits for a handler already running; later ones do nothing
        std::lock_guard<std::mutex> alive(callback_guard_->mutex);
        callback_guard_->alive = false;
    }
    live_.reset();   // MIDI In first: its inputs and its engine use the output
    cancel_load();
    abandon_output_open();   // its thread holds the output it opens
    engine_.set_playback_ended_handler(std::function<void()>());
    engine_.set_final_reset_finished_handler(std::function<void()>());   // a reset may outlive this object
    engine_.set_playback_failed_handler(std::function<void(const engine::EngineError&)>());
    engine_.dispose();
}

// ------------------------------------------------------------------ messages

namespace {

// The plain sentence for a failure whose lower-level text is technical: it names what the person was doing.
std::string plain_sentence_for(const std::string& title)
{
    if (title == "Unable to start playback") return "Playback could not be started.";
    if (title == "Unable to change MIDI output") return "The MIDI output could not be changed.";
    if (title == "Unable to pause playback") return "Playback could not be paused.";
    if (title == "Unable to pause MIDI output safely") return "The MIDI output could not be paused safely.";
    if (title == "Unable to stop playback") return "Playback could not be stopped.";
    if (title == "Unable to stop MIDI output safely") return "The MIDI output could not be stopped safely.";
    if (title == "Unable to seek") return "Playback could not move to that position.";
    if (title == "Unable to seek safely") return "The MIDI output could not move to that position safely.";
    if (title == "Playback error") return "Playback stopped because of an error.";
    if (title == "Unable to load MIDI file") return "The MIDI file could not be loaded.";
    return "The action could not be completed.";
}

} // namespace

void PlayerController::message(UiMessage::Kind kind, const std::string& title, const std::string& text)
{
    message_explained(kind, title, explain_error(text, plain_sentence_for(title)));
}

void PlayerController::message_explained(UiMessage::Kind kind, const std::string& title, const ErrorText& text)
{
    UiMessage m;
    m.kind = kind;
    m.title = title;
    m.text = join_error_text(text);
    messages_.push_back(m);
}

std::vector<UiMessage> PlayerController::take_messages()
{
    std::vector<UiMessage> out;
    out.swap(messages_);
    return out;
}

bool PlayerController::engine_failed(const engine::EngineError& error, const char* title)
{
    if (error.ok()) return false;
    output_error_ = error.message;
    message_explained(UiMessage::Error, title, explain_engine_error(error, plain_sentence_for(title)));
    return true;
}

int64_t PlayerController::clock_microseconds()
{
    platform::Clock& clock = env_.services->clock();
    int64_t ticks = clock.now_ticks();
    int64_t frequency = clock.frequency();
    if (frequency <= 0) return 0;
    return (ticks / frequency) * 1000000 + (ticks % frequency) * 1000000 / frequency;
}

void PlayerController::schedule_analysis_refresh() { ++analysis_revision_; }

// ------------------------------------------------------------------ small queries

bool PlayerController::engine_active()
{
    PlaybackState state = engine_.state();
    return state == PlaybackState::Playing || state == PlaybackState::Paused;
}

OverflowPolicy PlayerController::selected_overflow_policy() const
{
    if (overflow_selected_ < 0 || overflow_selected_ >= static_cast<int>(overflow_items_.size()))
        return OverflowPolicy::DropNewest;
    return overflow_items_[static_cast<size_t>(overflow_selected_)].policy;
}

ProcessingMode PlayerController::selected_processing_mode() const
{
    if (per_note_gate_) return ProcessingMode::PerNoteIntervalGate;
    if (delayed_note_off_) return ProcessingMode::DelayedNoteOff;
    if (note_attack_limit_) return ProcessingMode::NoteAttackLimit;
    if (output_rate_limit_) return ProcessingMode::OutputRateLimit;
    return queue_check_ ? ProcessingMode::Drop : ProcessingMode::Queue;
}

bool PlayerController::is_unsupported_forward_queue_selection()
{
    if (per_note_gate_ || delayed_note_off_ || note_attack_limit_ || output_rate_limit_ || !queue_check_ ||
        engine_.simulate_slowdown() || !apply_queue_limit_without_slowdown_)
        return false;
    return policy_takes_back_sent_midi(selected_overflow_policy());
}

void PlayerController::set_compact(bool compact) { compact_ = compact; }

// ------------------------------------------------------------------ overflow choices

void PlayerController::populate_overflow_policies(bool ageMode, OverflowPolicy requested)
{
    overflow_items_.clear();
    if (!ageMode) {
        // DD-025: the complete-note choices come first; "Drop newest events" (the default policy) is no longer first.
        overflow_items_.push_back({ OverflowPolicy::DropIncomingCompleteNotes, "Drop incoming complete notes" });
        overflow_items_.push_back({ OverflowPolicy::DropOldestCompleteNote, "Drop oldest complete note" });
        overflow_items_.push_back({ OverflowPolicy::DropNewest, "Drop newest events" });
        overflow_items_.push_back({ OverflowPolicy::DropOldest, "Drop oldest events" });
        overflow_items_.push_back({ OverflowPolicy::ClearBufferAndCatchUp, "Clear buffer and jump to realtime" });
        overflow_items_.push_back({ OverflowPolicy::DropBackgroundNotes, "Drop background notes" });
    }
    else {
        // DD-086 (user decision, prompt 009): with a waiting-time limit "Clear buffer and jump to realtime" (the default
        // of this list) comes first; the other two keep their order below it. The selection is kept by policy, not index.
        overflow_items_.push_back({ OverflowPolicy::ClearBufferAndCatchUp, "Clear buffer and jump to realtime" });
        overflow_items_.push_back({ OverflowPolicy::DropOldestCompleteNote, "Drop oldest complete note (soft limit)" });
        overflow_items_.push_back({ OverflowPolicy::DropOldest, "Drop oldest events" });
        if (requested == OverflowPolicy::DropNewest || requested == OverflowPolicy::DropIncomingCompleteNotes)
            requested = OverflowPolicy::ClearBufferAndCatchUp;
    }
    int selected = 0;
    for (size_t i = 0; i < overflow_items_.size(); ++i)
        if (overflow_items_[i].policy == requested) { selected = static_cast<int>(i); break; }
    overflow_selected_ = selected;
    // v1 calls OverflowPolicyChanged here once the window is built (the playback buttons exist).
    overflow_policy_changed();
}

void PlayerController::overflow_policy_changed()
{
    OverflowPolicy policy = selected_overflow_policy();
    if (queue_age_limit_enabled_) remembered_age_overflow_policy_ = policy;
    else remembered_event_overflow_policy_ = policy;
    engine_.set_overflow_policy(policy);
    overflow_tooltip_ = policy == OverflowPolicy::DropIncomingCompleteNotes
        ? "When the queue is full, drops the new note and keeps each note whole.\r\nA note is dropped completely, never only its start or its end. The ends of other notes and all other messages are still accepted, so the queue can go a little over its limit. A change while a song plays counts from the next time the queue is full."
        : policy == OverflowPolicy::DropOldestCompleteNote
            ? "When the queue is full, drops the oldest waiting note and keeps each note whole.\r\nA note is dropped with its start and its end, so no note is left sounding. The ends of notes already sent are kept and can go over the limit. If no waiting note can be dropped, new MIDI is dropped instead."
            : policy == OverflowPolicy::DropBackgroundNotes
                ? "When the queue is full, drops the least important waiting note and keeps each note whole.\r\nNotes inside a chord go first; bass and melody notes are kept longer. After that, soft and short notes go first, and every track and drum keeps a fair share. The ends of notes already sent and other needed messages are always kept, so the queue can go a little over its limit."
                : policy == OverflowPolicy::DropOldest
                    ? "When the queue is full, drops the oldest waiting events.\r\nMIDI that was already sent cannot be taken back."
                    : policy == OverflowPolicy::ClearBufferAndCatchUp
                        ? "When the queue is full, empties it and jumps to the current time.\r\nMIDI that was already sent cannot be taken back."
                        : "When the queue is full, drops the newest events.\r\nA change while a song plays counts from the next time the queue is full.";
    schedule_analysis_refresh();
}

void PlayerController::set_overflow_selection(int index)
{
    if (index < 0 || index >= static_cast<int>(overflow_items_.size())) return;
    // usable during forward-only playback too. The worker reads the policy at each event, so the two
    // choices the forward-only queue supports apply at once; any other would take back MIDI already sent (the worker would
    // stop with an error), so while playing or paused it is refused with the message Play gives and the choice stays.
    if ((engine_active() || start_pending()) && forward_only_queue()) {
        const OverflowPolicy wanted = overflow_items_[static_cast<size_t>(index)].policy;
        if (wanted != OverflowPolicy::DropNewest && wanted != OverflowPolicy::DropIncomingCompleteNotes) {
            refresh();
            message(UiMessage::Information, kForwardQueuePolicyTitle, kForwardQueuePolicyText);
            return;
        }
    }
    overflow_selected_ = index;
    overflow_policy_changed();
}

// ------------------------------------------------------------------ queue limit controls

void PlayerController::configure_queue_limit_controls()
{
    bool intervalGate = per_note_gate_ || delayed_note_off_;
    if (intervalGate) {
        queue_check_ = interval_polyphony_limit_enabled_;
        queue_value_.set_range(1, engine::EngineCore::kDefaultIntervalPolyphonyLimit);
        queue_value_.increment = 1;
        queue_value_.set_value(std::max<int64_t>(1, std::min<int64_t>(engine::EngineCore::kDefaultIntervalPolyphonyLimit,
            remembered_interval_polyphony_limit_)));
        queue_value_name_ = "Maximum note messages in one interval";
        events_label_ = compact_ ? "notes" : "note messages/interval";
        queue_check_tooltip_ =
            "Limits how many note messages are sent in each short interval.\r\nIt counts the starts and the ends of notes. It does not limit how many notes sound at once.";
        queue_value_tooltip_ =
            "Sets the most note messages sent in one interval.\r\nFrom 1 to 128. The ends of notes that are sounding go first; those that do not fit go into the next interval.";
        overflow_tooltip_ =
            "The interval limit has its own fixed way of dropping whole notes, so the Overflow choices are not used.";
        engine_.set_interval_polyphony_limit_enabled(interval_polyphony_limit_enabled_);
        engine_.set_interval_polyphony_limit(remembered_interval_polyphony_limit_);
    }
    else if (queue_age_limit_enabled_) {
        queue_check_tooltip_ = "Turns the limit on how long an event may wait in the queue on or off.";
        queue_value_.set_range(1, 1800000000);
        queue_value_.increment = 1000;
        queue_value_.set_value(std::max<int64_t>(1, std::min<int64_t>(1800000000LL, remembered_queue_age_limit_)));
        queue_value_name_ = "Queue waiting-time limit in microseconds";
        events_label_ = "\xC2\xB5s";
        queue_value_tooltip_ =
            "Sets the longest time an event may wait in the queue.\r\nFrom 1 \xC2\xB5s to 30 minutes. When an event has waited longer, the Overflow choice decides what is dropped. Click to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for single microseconds.";
        engine_.set_queue_age_limit_microseconds(remembered_queue_age_limit_);
    }
    else {
        queue_check_tooltip_ = "Turns the limit on how many events may wait in the queue on or off.";
        queue_check_ = remembered_ordinary_queue_limit_enabled_;
        queue_value_.set_range(1, 1000000);
        queue_value_.increment = 100;
        queue_value_.set_value(remembered_event_count_limit_);
        queue_value_name_ = "Queue length limit";
        events_label_ = "events";
        queue_value_tooltip_ =
            "Sets how many events may wait in the queue.\r\nClick to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for single events; Up and Down change it by 100. A change while a song plays never drops events that are already waiting.";
        engine_.set_queue_length_limit(remembered_event_count_limit_);
    }
}

void PlayerController::set_queue_age_limit_enabled(bool enabled)
{
    if (per_note_gate_ || delayed_note_off_) return;
    if (queue_age_limit_enabled_ == enabled) return;
    if (enabled) {
        remembered_event_count_limit_ = static_cast<int>(queue_value_.value);
        remembered_event_overflow_policy_ = selected_overflow_policy();
        if (apply_queue_limit_without_slowdown_) {
            apply_queue_limit_without_slowdown_ = false;
            engine_.set_apply_queue_limit_without_slowdown(false);
            synchronize_rate_processing();   // the slowdown comes back, as when Apply is turned off by itself
        }
    }
    else {
        remembered_queue_age_limit_ = queue_value_.value;
        remembered_age_overflow_policy_ = selected_overflow_policy();
    }
    queue_age_limit_enabled_ = enabled;
    engine_.set_queue_age_limit_enabled(enabled);
    configure_queue_limit_controls();
    populate_overflow_policies(enabled, enabled ? remembered_age_overflow_policy_ : remembered_event_overflow_policy_);
}

void PlayerController::set_queue_limit_checked(bool checked)
{
    // while playing, the change restarts playback at the same place (see apply_menu_toggle).
    if (checked != queue_check_ &&
        refuse_forward_only_change(per_note_gate_ || delayed_note_off_ || note_attack_limit_ || output_rate_limit_, checked,
            apply_queue_limit_without_slowdown_ && !queue_age_limit_enabled_, selected_overflow_policy()))
        return;   //
    if (engine_active()) {
        if (checked == queue_check_) return;
        apply_menu_toggle([this, checked] { set_queue_limit_checked(checked); });
        refresh();
        return;
    }
    queue_check_ = checked;
    // QueueLimitChanged
    if (per_note_gate_ || delayed_note_off_) {
        interval_polyphony_limit_enabled_ = queue_check_;
        engine_.set_interval_polyphony_limit_enabled(interval_polyphony_limit_enabled_);
        refresh();
        schedule_analysis_refresh();
        return;
    }
    remembered_ordinary_queue_limit_enabled_ = queue_check_;
    if (queue_check_ && apply_queue_limit_without_slowdown_ && selected_rate_choice_ == RateModelChoice::None)
        apply_rate_choice(choice_for_ordinary_mode(last_ordinary_service_mode_));
    else
        synchronize_rate_processing();
    refresh();
    schedule_analysis_refresh();
}

// the forward-only queue (Apply queue limit without slowdown, no slowdown, a queue limited by
// length), as the view's forwardModel and the engine's start (virtualForward) define it.
bool PlayerController::forward_only_queue()
{
    return !per_note_gate_ && !delayed_note_off_ && !note_attack_limit_ && !output_rate_limit_ && queue_check_ &&
        !engine_.simulate_slowdown() && apply_queue_limit_without_slowdown_ && !queue_age_limit_enabled_;
}

// a change during playback that would make the queue forward-only with an overflow policy that takes back
// MIDI already sent (the combination Play refuses, is_unsupported_forward_queue_selection) would stop playback with
// "Unable to change processing mode" at the restart. Refuse it as Play does, with Play's message; the change is not made
// and playback goes on. The arguments are the state after the change: limitingModel is an interval gate, Note attack
// limit, Output rate limit or (for a Rate model change) None, which never forms a forward-only queue.
bool PlayerController::refuse_forward_only_change(bool limitingModel, bool queueCheck, bool applyWithoutSlowdown,
    OverflowPolicy policy)
{
    if (!(engine_active() || start_pending()) || limitingModel || !queueCheck || !applyWithoutSlowdown || !policy_takes_back_sent_midi(policy))
        return false;
    refresh();
    message(UiMessage::Information, kForwardQueuePolicyTitle, kForwardQueuePolicyText);
    return true;
}

// a song that starts, or goes on, as soon as the output being opened is ready. A choice Play refuses would stop
// it with an error there, so it is refused as during playback.
bool PlayerController::start_pending() const
{
    return open_job_ && open_purpose_ != OpenPurpose::LiveFollow && !open_cancelled_;
}

// a playing song that goes on as soon as its new output is open: for the user it is playing.
bool PlayerController::output_changing() const { return start_pending() && open_purpose_ == OpenPurpose::ChangeOutput; }

bool PlayerController::queue_value_restarts()
{
    return engine_active() && queue_check_ && (per_note_gate_ || delayed_note_off_ || forward_only_queue());
}

int PlayerController::queue_value_meaning() const
{
    return (per_note_gate_ || delayed_note_off_) ? 0 : queue_age_limit_enabled_ ? 1 : 2;
}

// (review of 8afebac1): a drag gives a value every 4 pixels. Where each change restarts playback, a restart per
// step cut the sounding notes and stalled the window many times a second; the box now shows the step and playback
// restarts once, with the last value, when the drag ends (or after half a second without a step, if the window never
// reports the end).
void PlayerController::drag_queue_value(int64_t value)
{
    if (!queue_value_restarts()) {
        queue_drag_pending_ = false;
        apply_queue_value(value);   // live (read at each decision), as set_queue_value
        return;
    }
    Field shown = queue_value_;
    shown.set_value(value);
    queue_drag_value_ = shown.value;
    queue_drag_meaning_ = queue_value_meaning();
    queue_drag_at_us_ = clock_microseconds();
    queue_drag_pending_ = true;
}

void PlayerController::end_queue_value_drag()
{
    if (!queue_drag_pending_) return;
    commit_queue_drag();
    refresh();
}

// Called by end_queue_value_drag() and by refresh() itself, so it does not refresh.
void PlayerController::commit_queue_drag()
{
    if (!queue_drag_pending_) return;
    queue_drag_pending_ = false;
    if (queue_drag_meaning_ != queue_value_meaning()) return;   // the box means something else now: the step is dropped
    const int64_t wanted = queue_drag_value_;
    if (!queue_value_restarts()) apply_queue_value(wanted);   // playback stopped meanwhile: applied as it is
    else if (wanted != queue_value_.value) apply_menu_toggle([this, wanted] { apply_queue_value(wanted); });   // one restart
}

void PlayerController::set_queue_value(int64_t value)
{
    // the interval polyphony limit and the forward-only queue's length are read when the worker
    // starts (run_per_note_interval_gate, run_delayed_note_off and the ordered musical gate adapter; run_virtual_forward_drop_mode
    // and run_ordered_virtual_forward_mode), so a change while playing or paused restarts playback at the same place, the
    // restart the window-menu options use (apply_menu_toggle). The other queue values stay live (read at each decision).
    queue_drag_pending_ = false;   // a typed or picked value replaces a drag value still waiting
    if (queue_value_restarts()) {
        const int64_t before = queue_value_.value;
        queue_value_.set_value(value);
        const int64_t wanted = queue_value_.value;
        queue_value_.set_value(before);
        if (wanted == before) return;
        apply_menu_toggle([this, wanted] { apply_queue_value(wanted); });
        refresh();
        return;
    }
    apply_queue_value(value);
}

void PlayerController::apply_queue_value(int64_t value)
{
    queue_value_.set_value(value);
    // The ValueChanged handler built in BuildProcessingGroup.
    if (per_note_gate_ || delayed_note_off_) {
        remembered_interval_polyphony_limit_ = static_cast<int>(queue_value_.value);
        engine_.set_interval_polyphony_limit(remembered_interval_polyphony_limit_);
    }
    else if (queue_age_limit_enabled_) {
        remembered_queue_age_limit_ = queue_value_.value;
        engine_.set_queue_age_limit_microseconds(remembered_queue_age_limit_);
    }
    else {
        remembered_event_count_limit_ = static_cast<int>(queue_value_.value);
        engine_.set_queue_length_limit(remembered_event_count_limit_);
    }
    schedule_analysis_refresh();
}

// ------------------------------------------------------------------ system-menu toggles

// (project decision): none of these is greyed out during playback any more. "Chase MIDI state" and
// "Preserve playback queue on Pause and Seek" are read only at Play, Pause and Seek, so they change live. The other four
// change how the worker paces and limits the song, which it reads when it starts, so a change during playback restarts
// playback at the same place (the restart a processing-mode change uses: Wait keeps every waiting message; the Drop modes
// silence the sounding notes first, so nothing is left hanging).
void PlayerController::apply_menu_toggle(const std::function<void()>& change)
{
    if (!engine_active()) { change(); return; }
    try_restart_for_processing_mode_change(engine_.state(), change);
}

void PlayerController::toggle_apply_queue_limit_without_slowdown()
{
    // Turning it on also turns off the queue age limit, which brings back the event-count limit's overflow policy.
    if (!apply_queue_limit_without_slowdown_ &&
        refuse_forward_only_change(per_note_gate_ || delayed_note_off_ || note_attack_limit_ || output_rate_limit_, queue_check_,
            true, queue_age_limit_enabled_ ? remembered_event_overflow_policy_ : selected_overflow_policy()))
        return;
    apply_menu_toggle([this] {
        apply_queue_limit_without_slowdown_ = !apply_queue_limit_without_slowdown_;
        if (apply_queue_limit_without_slowdown_ && queue_age_limit_enabled_) {
            if (per_note_gate_ || delayed_note_off_) {
                // set_queue_age_limit_enabled() leaves an interval gate alone, so the age limit stayed on next to
                // Apply and the next ordinary model could not start ("Unable to change processing mode"). Turned off here
                // directly; the box shows the interval limit now, so the remembered waiting time and its policy are kept.
                queue_age_limit_enabled_ = false;
                engine_.set_queue_age_limit_enabled(false);
                populate_overflow_policies(false, remembered_event_overflow_policy_);
                configure_queue_limit_controls();   // the interval gate's own tooltips again
            }
            else set_queue_age_limit_enabled(false);
        }
        engine_.set_apply_queue_limit_without_slowdown(apply_queue_limit_without_slowdown_);
        if (apply_queue_limit_without_slowdown_ && queue_check_ && selected_rate_choice_ == RateModelChoice::None)
            apply_rate_choice(choice_for_ordinary_mode(last_ordinary_service_mode_));
        else
            synchronize_rate_processing();
    });
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::toggle_queue_age_limit()
{
    apply_menu_toggle([this] { set_queue_age_limit_enabled(!queue_age_limit_enabled_); });
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::toggle_state_chase()
{
    chase_midi_state_ = !chase_midi_state_;
    engine_.set_chase_midi_state_on_play_seek(chase_midi_state_);   // read at Play and Seek only: live
    refresh();
}

void PlayerController::toggle_preserve_pause_seek()
{
    preserve_queue_ = !preserve_queue_;
    engine_.set_preserve_playback_queue_on_pause_seek(preserve_queue_);   // read at Pause and Seek only: live
    refresh();
    schedule_analysis_refresh();   // a limited queue drops other messages with it on
}

void PlayerController::toggle_output_paced_timeline()
{
    apply_menu_toggle([this] {
        output_paced_ = !output_paced_;
        engine_.set_output_paced_timeline(output_paced_);
    });
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::set_output_paced_allowance_us(int64_t microseconds)
{
    if (microseconds < 0) microseconds = 0;
    if (microseconds > engine::EngineCore::kMaximumOutputPacedAllowanceMicroseconds)
        microseconds = engine::EngineCore::kMaximumOutputPacedAllowanceMicroseconds;
    if (microseconds == output_paced_allowance_us_) return;
    output_paced_allowance_us_ = microseconds;
    engine_.set_output_paced_allowance_microseconds(microseconds);
    refresh();
    if (output_paced_) schedule_analysis_refresh();
}

void PlayerController::toggle_scale_note_interval_by_traffic()
{
    apply_menu_toggle([this] {
        scale_note_interval_ = !scale_note_interval_;
        engine_.set_scale_note_interval_by_traffic(scale_note_interval_);
    });
    refresh();
    schedule_analysis_refresh();
}

// ------------------------------------------------------------------ restart on structural change

bool PlayerController::restart_for_processing_mode_change(PlaybackState previousState,
    const std::function<void()>& configureAfterStop)
{
    std::shared_ptr<engine::PlaybackSong> playbackSong = playback_song_;
    if (!playbackSong || !active_output_) {
        if (configureAfterStop) configureAfterStop();
        return true;
    }
    apply_tempo_if_due(true);
    PlaybackSnapshot before = engine_.snapshot();
    int64_t restartPosition = before.intended_timeline_microseconds;
    // in Wait mode the output keeps what it accepted but has not played yet (the built-in synth's own
    // backlog); the start below keeps it when it continues the same song on the same output in Wait mode, and
    // otherwise resets and silences the output as a plain stop does.
    engine::EngineError error = engine_.stop_for_restart();
    if (!error.ok()) throw Failure{ "Unable to change processing mode", error.message, is_timeout(error) };
    // (design A2): in Wait mode (Queue) the events that were waiting at the output are older than the song
    // clock; continue from the first event not yet sent so none of them is lost. Other modes may drop what waits.
    const int32_t resumeEventIndex = engine_.resume_event_index();
    selected_position_us_ = restartPosition;
    if (configureAfterStop) {
        try { configureAfterStop(); }
        catch (...) { engine_.stop(); throw; }   // no restart follows, so the kept backlog is silenced
    }
    playbackSong = playback_song_;
    if (resumeEventIndex >= 0 && selected_processing_mode() == engine::ProcessingMode::Queue && playbackSong == engine_song_)
        engine_.request_next_start_event_index(resumeEventIndex);
    // A restart continues where playback just was: the events at exactly that time were already sent (DD-007).
    error = engine_.start(playbackSong, engine_output(active_output_), selected_processing_mode(), restartPosition,
        previousState == PlaybackState::Paused, true);
    if (!error.ok()) {
        engine_.request_next_start_event_index(-1);   // never left for a later, unrelated start
        throw Failure{ "Unable to change processing mode", error.message, is_timeout(error) };
    }
    engine_song_ = playbackSong;
    reset_live_measurements();
    return true;
}

bool PlayerController::try_restart_for_processing_mode_change(PlaybackState previousState,
    const std::function<void()>& configureAfterStop)
{
    try {
        return restart_for_processing_mode_change(previousState, configureAfterStop);
    }
    catch (const Failure& failure) {
        output_error_ = failure.message;
        refresh();
        message(UiMessage::Error, failure.title, failure.message);
        return false;
    }
}

// ------------------------------------------------------------------ Rate model

void PlayerController::select_rate_choice(RateModelChoice choice) { apply_rate_choice(choice); }

void PlayerController::apply_rate_choice(RateModelChoice choice)
{
    PlaybackState previousState = engine_.state();
    RateModelChoice previousChoice = selected_rate_choice_;
    bool previousIntervalGate = is_interval_gate_choice(previousChoice);
    bool nextIntervalGate = is_interval_gate_choice(choice);
    if (previousIntervalGate) {
        interval_polyphony_limit_enabled_ = queue_check_;
        remembered_interval_polyphony_limit_ = static_cast<int>(queue_value_.value);
    }
    else remembered_ordinary_queue_limit_enabled_ = queue_check_;
    // None turns Apply queue limit without slowdown off itself (applyConfiguration below).
    if (previousChoice != choice &&
        refuse_forward_only_change(nextIntervalGate || choice == RateModelChoice::NoteAttackLimit ||
                choice == RateModelChoice::OutputRateLimit || choice == RateModelChoice::None,
            nextIntervalGate ? interval_polyphony_limit_enabled_ : remembered_ordinary_queue_limit_enabled_,
            apply_queue_limit_without_slowdown_ && !queue_age_limit_enabled_, selected_overflow_policy()))
        return;   // the Rate model view keeps the previous choice
    bool musicalBoundary = previousChoice != choice &&
        (is_musical_rate_choice(previousChoice) || is_musical_rate_choice(choice));
    bool structuralBoundary = musicalBoundary ||
        ((previousChoice == RateModelChoice::None) != (choice == RateModelChoice::None));
    ServiceDurationMode mode = (choice == RateModelChoice::NoteAttackLimit || choice == RateModelChoice::OutputRateLimit)
        ? ServiceDurationMode::EventsPerSecond
        : is_musical_rate_choice(choice) ? ServiceDurationMode::ProcessingTime
        : is_ordinary_rate_choice(choice) ? ordinary_mode_for_choice(choice) : last_ordinary_service_mode_;
    if (previousChoice == RateModelChoice::ProcessingTime) remembered_processing_us_ = engine_.processing_microseconds();
    else if (previousChoice == RateModelChoice::PerNoteIntervalGate) remembered_gate_us_ = engine_.processing_microseconds();
    else if (previousChoice == RateModelChoice::DelayedNoteOff) remembered_delayed_note_off_us_ = engine_.processing_microseconds();
    else if (previousChoice == RateModelChoice::EventsPerSecond) remembered_ordinary_event_rate_ = engine_.events_per_second();
    else if (previousChoice == RateModelChoice::NoteAttackLimit) remembered_attack_rate_ = engine_.events_per_second();
    else if (previousChoice == RateModelChoice::OutputRateLimit) remembered_output_rate_ = engine_.events_per_second();
    int64_t processing = choice == RateModelChoice::PerNoteIntervalGate ? remembered_gate_us_
        : choice == RateModelChoice::DelayedNoteOff ? remembered_delayed_note_off_us_
        : choice == RateModelChoice::ProcessingTime ? remembered_processing_us_ : engine_.processing_microseconds();
    int64_t eventRate = choice == RateModelChoice::NoteAttackLimit ? remembered_attack_rate_
        : choice == RateModelChoice::OutputRateLimit ? remembered_output_rate_
        : choice == RateModelChoice::EventsPerSecond ? remembered_ordinary_event_rate_ : engine_.events_per_second();
    bool applied = false;
    std::function<void()> applyConfiguration = [&]() {
        if (is_ordinary_rate_choice(choice)) last_ordinary_service_mode_ = mode;
        selected_rate_choice_ = choice;
        per_note_gate_ = choice == RateModelChoice::PerNoteIntervalGate;
        delayed_note_off_ = choice == RateModelChoice::DelayedNoteOff;
        note_attack_limit_ = choice == RateModelChoice::NoteAttackLimit;
        output_rate_limit_ = choice == RateModelChoice::OutputRateLimit;
        queue_check_ = nextIntervalGate ? interval_polyphony_limit_enabled_ : remembered_ordinary_queue_limit_enabled_;
        configure_queue_limit_controls();
        if (!nextIntervalGate) overflow_policy_changed();
        if (choice == RateModelChoice::None && apply_queue_limit_without_slowdown_ && queue_check_) {
            apply_queue_limit_without_slowdown_ = false;
            engine_.set_apply_queue_limit_without_slowdown(false);
        }
        engine_.set_service_configuration(mode, processing, engine_.midi_bitrate(), eventRate);
        synchronize_rate_processing();
        applied = true;
        configure_service_controls();
    };
    if (structuralBoundary && (previousState == PlaybackState::Playing || previousState == PlaybackState::Paused)) {
        if (!try_restart_for_processing_mode_change(previousState, applyConfiguration) && !applied)
            return;   // the Rate model view keeps the previous choice
    }
    else applyConfiguration();
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::synchronize_rate_processing()
{
    bool forward = is_ordinary_rate_choice(selected_rate_choice_) && queue_check_ && apply_queue_limit_without_slowdown_;
    engine_.set_simulate_slowdown(is_ordinary_rate_choice(selected_rate_choice_) && !forward);
}

void PlayerController::configure_service_controls()
{
    rate_drag_pending_ = false;   // the number and the slider are set from the engine here: they mean something else now
    ServiceDurationMode mode = engine_.service_duration_mode();
    if (mode == ServiceDurationMode::MidiBitrate) {
        processing_name_ = "MIDI bitrate in bits per second";
        processing_value_.set_range(1, 100000000);
        processing_value_.increment = 100;
        processing_value_.set_value(std::min<int64_t>(processing_value_.maximum, engine_.midi_bitrate()));
        slider_value_ = bitrate_to_slider(engine_.midi_bitrate());
    }
    else if (mode == ServiceDurationMode::EventsPerSecond) {
        processing_name_ = note_attack_limit_ ? "Maximum note starts per second"
            : output_rate_limit_ ? "Maximum output rate in events per second" : "Events per second";
        processing_value_.set_range(0, 9999999);
        processing_value_.increment = 1;
        processing_value_.set_value(engine_.events_per_second());
        slider_value_ = event_rate_to_slider(engine_.events_per_second());
    }
    else {
        processing_name_ = delayed_note_off_ ? "Minimum NoteOn duration in microseconds"
            : "Processing time per event in milliseconds";
        processing_value_.set_range(0, processing_value_.maximum);
    }
    if (mode == ServiceDurationMode::MidiBitrate) update_bitrate_summary();
    else if (mode == ServiceDurationMode::EventsPerSecond) update_event_rate_summary(engine_.events_per_second());
    else apply_processing_microseconds(engine_.processing_microseconds(), false);   // SetProcessingMicroseconds
    if (selected_rate_choice_ == RateModelChoice::None) slider_value_ = 0;
}

void PlayerController::apply_processing_microseconds(int64_t microseconds, bool fromNumeric)
{
    if (microseconds < 0) microseconds = 0;
    if (microseconds > 1000000) microseconds = 1000000;
    rate_drag_pending_ = false;   // a typed or picked value replaces a drag value still waiting
    int64_t previousMicroseconds = engine_.processing_microseconds();
    PlaybackState previousState = engine_.state();
    engine_.set_processing_microseconds(microseconds);
    if (per_note_gate_) remembered_gate_us_ = microseconds;
    else if (delayed_note_off_) remembered_delayed_note_off_us_ = microseconds;
    else if (selected_rate_choice_ == RateModelChoice::ProcessingTime) remembered_processing_us_ = microseconds;
    if (!fromNumeric || processing_value_.value != microseconds) {
        processing_value_.increment = 1;
        processing_value_.maximum = 1000000;
        processing_value_.set_value(microseconds);
    }
    slider_value_ = microseconds_to_slider(microseconds);
    update_processing_summary(microseconds);
    if ((per_note_gate_ || delayed_note_off_) && previousMicroseconds != microseconds &&
        (previousState == PlaybackState::Playing || previousState == PlaybackState::Paused))
        try_restart_for_processing_mode_change(previousState);
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::update_processing_summary(int64_t)
{
    processing_tooltip_ = per_note_gate_
        ? "Sets the time between note changes for the per-note gate.\r\nEach pitch can start or end one note in this time. Click to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for steps of 0.001 ms. With \"Scale note interval by note traffic\", the more notes were sent together, the longer the next ones wait. A change while a song plays restarts the sound from the same place."
        : delayed_note_off_
            ? "Sets the shortest time a note sounds and the time between note changes.\r\nAfter a note ends, its pitch rests for a quarter of this time (40 ms at most) before it can sound again. Click to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for single microseconds. With \"Scale note interval by note traffic\", the more notes were sent together, the longer the next ones wait. A change while a song plays restarts the sound from the same place."
            : "Sets how long the simulated synthesizer takes per event.\r\nClick to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for steps of 0.001 ms. A change while a song plays counts from the next event.";
    slider_tooltip_ = per_note_gate_
        ? "Sets the time between note changes for the per-note gate.\r\nEach pitch can start or end one note in this time; at 0 there is no such wait. With \"Scale note interval by note traffic\", a chord still starts together, and the more notes it had, the longer the next ones wait. A change while a song plays restarts the sound from the same place."
        : delayed_note_off_
            ? "Sets the shortest time a note sounds.\r\nIt counts for each pitch, over all tracks and channels together. A pitch struck again too soon is joined with the earlier note or waits a moment. A change while a song plays restarts the sound from the same place."
            : "Sets how long the simulated synthesizer takes per event.\r\nClick or drag. The slider moves in fine steps up to 5 ms and in larger ones above. A change while a song plays counts from the next event.";
}

void PlayerController::update_bitrate_summary()
{
    processing_tooltip_ =
        "Sets the simulated MIDI bitrate.\r\nClick to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for single bits per second; Up and Down change it by 100. A change while a song plays counts from the next event.";
    slider_tooltip_ =
        "Sets the simulated MIDI bitrate.\r\nA MIDI cable carries 31,250 bits per second, and each MIDI byte takes 10 bits. A change while a song plays counts from the next event.";
}

void PlayerController::update_event_rate_summary(int64_t rate)
{
    if (note_attack_limit_) {
        processing_tooltip_ =
            "Sets how many note starts per second are allowed.\r\nNote starts are spread out to this rate; notes that do not fit are dropped, and a quiet passage saves nothing up for a busy one. The ends of notes and other messages are not limited. A change while a song plays restarts the sound from the same place.";
        slider_tooltip_ =
            "Sets how many note starts per second are allowed.\r\nWhen several notes start together and not all fit, the more important ones are played. A note is dropped completely, never only its start or its end.";
        return;
    }
    if (output_rate_limit_) {
        processing_tooltip_ =
            "Sets the most MIDI messages sent per second.\r\nMessages are spread out to this rate, and a quiet passage saves nothing up for a busy one. The ends of notes and other needed messages are still sent when they go over it. A change while a song plays restarts the sound from the same place.";
        slider_tooltip_ =
            "Sets the most MIDI messages sent per second.\r\nIt counts all messages together. Notes that do not fit are dropped; they are not played later.";
        return;
    }
    processing_tooltip_ =
        "Sets how many events per second the simulated synthesizer handles.\r\nClick to type a value (Enter applies, Escape cancels) or drag sideways. Hold Shift while dragging for single events per second. A change while a song plays counts from the next event.";
    slider_tooltip_ = rate == 0
        ? "Sets how many events per second are handled.\r\nNow unlimited: nothing is slowed down. Move the slider to the right for 1 to 9,999,999 events per second."
        : "Sets how many events per second are handled.\r\nThe left half covers 1 to 100 events per second in small, even steps, the right half the higher rates. You can type an exact value in the box beside it. A change while a song plays counts from the next event.";
}

void PlayerController::apply_midi_bitrate(int64_t bitrate, bool fromNumeric)
{
    if (bitrate < 1) bitrate = 1;
    if (bitrate > 100000000) bitrate = 100000000;
    engine_.set_midi_bitrate(bitrate);
    if (!fromNumeric) processing_value_.set_value(bitrate);
    slider_value_ = bitrate_to_slider(bitrate);
    update_bitrate_summary();
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::apply_events_per_second(int64_t rate, bool fromNumeric)
{
    rate = std::max<int64_t>(0, std::min<int64_t>(9999999, rate));
    rate_drag_pending_ = false;
    int64_t previous = engine_.events_per_second();
    PlaybackState previousState = engine_.state();
    engine_.set_events_per_second(rate);
    if (note_attack_limit_) remembered_attack_rate_ = rate;
    else if (output_rate_limit_) remembered_output_rate_ = rate;
    else if (selected_rate_choice_ == RateModelChoice::EventsPerSecond) remembered_ordinary_event_rate_ = rate;
    if (!fromNumeric) processing_value_.set_value(rate);
    slider_value_ = event_rate_to_slider(rate);
    update_event_rate_summary(rate);
    if ((note_attack_limit_ || output_rate_limit_) && previous != rate &&
        (previousState == PlaybackState::Playing || previousState == PlaybackState::Paused))
        try_restart_for_processing_mode_change(previousState);
    refresh();
    schedule_analysis_refresh();
}

void PlayerController::set_processing_value(int64_t value)
{
    processing_value_.set_value(value);
    ServiceDurationMode mode = engine_.service_duration_mode();
    if (mode == ServiceDurationMode::MidiBitrate) apply_midi_bitrate(processing_value_.value, true);
    else if (mode == ServiceDurationMode::EventsPerSecond) apply_events_per_second(processing_value_.value, true);
    else apply_processing_microseconds(processing_value_.value, true);
}

void PlayerController::set_tempo_percent(int percent)
{
    percent = std::max(10, std::min(400, percent));
    if (percent == tempo_box_) return;
    tempo_box_ = percent;   // the box shows the number at once
    apply_tempo_if_due(false);
    refresh();
}

// Gives the number in the box to the engine. While a song plays, at most one change goes to the engine every 50 ms:
// each change adds a segment to the engine's tempo map (which holds 16,384), and a long drag produces one per mouse
// step. A change that has to wait stays in the box and is given over by the next refresh() once the 50 ms have passed
// (the periodic update that every window already runs while playing), so the number last shown is always the one
// playing. A change made while nothing plays, or after 50 ms of quiet (a typed number), goes over at once.
void PlayerController::apply_tempo_if_due(bool force)
{
    if (tempo_box_ == tempo_percent_) return;
    const int64_t kTempoIntervalMicroseconds = 50000;
    int64_t now = clock_microseconds();
    if (!force && tempo_applied_once_ && now - tempo_applied_at_us_ < kTempoIntervalMicroseconds &&
        engine_.state() == PlaybackState::Playing)
        return;
    tempo_percent_ = tempo_box_;
    tempo_map_.reset(tempo_percent_);
    engine_.set_tempo_scale(tempo_percent_);   // while playing: re-anchors at the current position, nothing jumps
    int actual = engine_.tempo_scale();
    if (actual != tempo_percent_) {   // the engine's map was full (a very long play-through): show what really plays
        tempo_percent_ = tempo_box_ = actual;
        tempo_map_.reset(actual);
    }
    tempo_applied_at_us_ = now;
    tempo_applied_once_ = true;
    ++tempo_changes_applied_;
    schedule_analysis_refresh();
}

std::shared_ptr<engine::PlaybackSong> PlayerController::effective_song() const
{
    if (!playback_song_ || tempo_percent_ == 100) return playback_song_;
    if (scaled_song_ && scaled_source_ == playback_song_ && scaled_percent_ == tempo_percent_) return scaled_song_;
    // A copy of the song whose event times are the scaled ones; the map and the original live as long as the copy.
    struct Keep {
        std::shared_ptr<engine::PlaybackSong> base;
        models::TimeMap map;
    };
    std::shared_ptr<Keep> keep = std::make_shared<Keep>();
    keep->base = playback_song_;
    keep->map.reset(tempo_percent_);
    std::shared_ptr<engine::PlaybackSong> copy = std::make_shared<engine::PlaybackSong>(*playback_song_);
    copy->events.map = &keep->map;
    copy->duration_us = keep->map.to_timeline(playback_song_->duration_us);
    copy->keep_alive = keep;
    scaled_source_ = playback_song_;
    scaled_song_ = copy;
    scaled_percent_ = tempo_percent_;
    return copy;
}

namespace {

// "120", "133.3": the tempo in beats per minute, a decimal place only when it is not whole.
std::string format_bpm(double bpm, const format::NumberCulture& culture)
{
    double rounded = std::floor(bpm + 0.5);
    if (std::fabs(bpm - rounded) < 0.05) return format::format_trimmed(rounded, 0, culture);
    return format::format_trimmed(bpm, 1, culture);
}

// The tempo (microseconds per quarter note) the file has at `positionUs`; 120 BPM before its first tempo change.
int32_t file_tempo_at(const Song& song, int64_t positionUs)
{
    int32_t tempo = 500000;
    size_t low = 0, high = song.tempo_map.size();
    while (low < high) {   // the last entry at or before the position
        size_t middle = low + (high - low) / 2;
        if (song.tempo_map[middle].time_us <= positionUs) low = middle + 1;
        else high = middle;
    }
    if (low > 0) tempo = song.tempo_map[low - 1].microseconds_per_quarter;
    return tempo > 0 ? tempo : 500000;
}

} // namespace

void PlayerController::set_slider(int sliderValue)
{
    sliderValue = std::max(0, std::min(kSliderScaleMaximum, sliderValue));
    slider_value_ = sliderValue;
    ServiceDurationMode mode = engine_.service_duration_mode();
    if (mode == ServiceDurationMode::MidiBitrate) apply_midi_bitrate(slider_to_bitrate(sliderValue), false);
    else if (mode == ServiceDurationMode::EventsPerSecond) apply_events_per_second(slider_to_event_rate(sliderValue), false);
    else apply_processing_microseconds(slider_to_microseconds(sliderValue), false);
}

// these four rates are read when the playback thread starts, so a change restarts playback (apply_processing_microseconds,
// apply_events_per_second). A drag gives a step for every few pixels, and each one cut the sounding notes.
bool PlayerController::rate_value_restarts()
{
    const PlaybackState state = engine_.state();
    return (per_note_gate_ || delayed_note_off_ || note_attack_limit_ || output_rate_limit_) &&
        (state == PlaybackState::Playing || state == PlaybackState::Paused);
}

void PlayerController::hold_rate_step(int64_t value, int sliderValue)
{
    processing_value_.set_value(value);
    slider_value_ = sliderValue;
    if (note_attack_limit_ || output_rate_limit_) update_event_rate_summary(value);
    else update_processing_summary(value);
    rate_drag_value_ = processing_value_.value;
    rate_drag_at_us_ = clock_microseconds();
    rate_drag_pending_ = true;
}

void PlayerController::drag_slider(int sliderValue)
{
    sliderValue = std::max(0, std::min(kSliderScaleMaximum, sliderValue));
    if (!rate_value_restarts()) set_slider(sliderValue);
    else hold_rate_step(note_attack_limit_ || output_rate_limit_ ? slider_to_event_rate(sliderValue) : slider_to_microseconds(sliderValue), sliderValue);
}

void PlayerController::drag_processing_value(int64_t value)
{
    if (!rate_value_restarts()) set_processing_value(value);
    else {
        value = std::max(processing_value_.minimum, std::min(processing_value_.maximum, value));
        hold_rate_step(value, note_attack_limit_ || output_rate_limit_ ? event_rate_to_slider(value) : microseconds_to_slider(value));
    }
}

void PlayerController::end_rate_drag()
{
    if (!rate_drag_pending_) return;
    commit_rate_drag();
    refresh();
}

void PlayerController::commit_rate_drag()
{
    if (!rate_drag_pending_) return;
    rate_drag_pending_ = false;
    set_processing_value(rate_drag_value_);   // one restart, or none when it is the value in force
}

void PlayerController::din_preset() { apply_midi_bitrate(models::kFivePinDinBitrate, false); }

int64_t PlayerController::scrub_value(bool processingField, int64_t start, int64_t pixels)
{
    // DD-104: one logarithmic feel over each box's whole range (same limits as v1's mappings).
    if (processingField) {
        ServiceDurationMode mode = engine_.service_duration_mode();
        if (mode == ServiceDurationMode::MidiBitrate) return log_scrub_value(static_cast<int>(start), pixels, 1, 100000000);
        if (mode == ServiceDurationMode::EventsPerSecond) return log_scrub_value(static_cast<int>(start), pixels, 0, 9999999);
        return log_scrub_value(static_cast<int>(start), pixels, 0, 1000000);
    }
    if (per_note_gate_ || delayed_note_off_) return start + pixels / 4;   // 1..128: linear (unused: the field scrubs linearly)
    return queue_age_limit_enabled_ ? log_scrub_value(static_cast<int>(start), pixels, 1, 1800000000)
                                    : log_scrub_value(static_cast<int>(start), pixels, 1, 1000000);
}

// ------------------------------------------------------------------ output

void PlayerController::close_output(const std::shared_ptr<platform::MidiOutput>& output)
{
    if (!output) return;
    // the engine may still be resetting it in the background (or a close is already waiting for that): the close
    // waits too, so nothing calls into the provider from two threads (m2-after-ss: KDMAPI off while playing reset and
    // terminated SnappySynth while its own reset ran, "KDMAPI stream reset aborted: terminate failed", then 0xC0000005).
    if (engine_.final_reset_running_milliseconds() != 0 || !deferred_closes_.empty() || open_job_) {
        if (std::find(deferred_closes_.begin(), deferred_closes_.end(), output) == deferred_closes_.end())
            deferred_closes_.push_back(output);
        return;
    }
    output->close();
}

// pump(): the closes that waited for a final reset, once none runs and no open job will take them.
void PlayerController::close_deferred_outputs()
{
    if (deferred_closes_.empty() || open_job_ || engine_.final_reset_running_milliseconds() != 0) return;
    std::vector<std::shared_ptr<platform::MidiOutput> > closes;
    closes.swap(deferred_closes_);
    for (size_t i = 0; i < closes.size(); ++i) {
        if (closes[i] == active_output_) continue;   // chosen again meanwhile and in use: it stays open
        closes[i]->close();
    }
}

// the open itself, on the window thread or on a thread of its own; touches only the plan's outputs.
struct PlayerController::OpenJob {
    OutputOpenPlan plan;
    platform::OutputStatus first, second;
    bool used_fallback = false;
    std::atomic<bool> done{ false };
    std::unique_ptr<platform::Thread> thread;
    // closes that waited for the engine's background reset, done here first; the open itself also waits for
    // that reset and runs while no other reset can start (engine run_after_final_resets).
    std::vector<std::shared_ptr<platform::MidiOutput> > close_first;
    std::shared_ptr<engine::EngineCore> engine;
    void run()
    {
        if (!engine) { open_now(); return; }
        if (!engine->run_after_final_resets(engine::EngineCore::kFinalResetHungMilliseconds, [this] { open_now(); })) {
            first = platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation,
                "The MIDI output did not finish its reset within " + std::to_string(engine::EngineCore::kFinalResetHungMilliseconds / 1000) +
                " seconds after playback stopped, so it was not opened. The synthesizer may have stopped answering; if it never does, "
                "close this program and start it again.");
            if (plan.fallback) { used_fallback = true; second = first; }   // nothing was opened
        }
    }
    void open_now()
    {
        // An output both closed and opened here (KDMAPI off and on again) is closed first, so the open starts it afresh.
        for (size_t i = 0; i < close_first.size(); ++i) close_first[i]->close();
        close_first.clear();
        first = plan.output->open(plan.device_id);
        if (first.ok() || !plan.fallback) return;
        if (plan.close_first_on_fallback) plan.output->close();
        used_fallback = true;
        second = plan.fallback->open(plan.device_id);
    }
    bool uses(const std::shared_ptr<platform::MidiOutput>& o) const { return o && (o == plan.output || o == plan.fallback); }
};

namespace {
// Most opens take a few milliseconds: the window waits this long, so they finish at once and show no "Opening" state.
const int32_t kOpenInlineWaitMilliseconds = 100;
}

std::shared_ptr<platform::MidiOutput> PlayerController::open_selected_output(Failure& failure)
{
    OpenJob job;
    if (!plan_output_open(job.plan, failure)) return nullptr;
    job.run();
    return finish_output_open(job, failure);
}

std::shared_ptr<platform::MidiOutput> PlayerController::finish_output_open(const OpenJob& job, Failure& failure)
{
    if (job.plan.fallback) {   // DD-085: a direct attempt; its answer is shown in the Direct box
        direct_outcome_device_ = output_index_;
        if (!job.used_fallback) {
            direct_outcome_ = DirectOutcome::InUse;
            direct_outcome_text_ = direct_->path_description();
            return job.plan.output;
        }
        direct_outcome_ = DirectOutcome::Unavailable;
        direct_outcome_text_ = job.first.message;
        if (!job.second.ok()) { failure.message = job.second.message; return nullptr; }
        return job.plan.fallback;
    }
    if (!job.first.ok()) { failure.message = job.first.message; return nullptr; }
    return job.plan.output;
}

bool PlayerController::plan_output_open(OutputOpenPlan& plan, Failure& failure)
{
    direct_outcome_ = DirectOutcome::NotTried;
    direct_outcome_device_ = -1;
    if (kdmapi_checked_) {
        release_active_unless(kdmapi_);
        if (!kdmapi_) { failure.message = "KDMAPI is not available."; failure.title = "Unable to start playback"; return false; }
        plan.output = kdmapi_;
        return true;
    }
    ensure_devices();
    if (output_index_ == 0) {
        release_active_unless(null_);
        plan.output = null_;
        return true;
    }
    if (output_index_ - 1 >= static_cast<int>(devices_.size()) || !winmm_) {
        failure.message = "No Windows MIDI output device is selected.";
        return false;
    }
    // the selection is a name plus an ordinal among the devices of that name. Device numbers move when
    // another device is unplugged, so the list is read again and the selection is mapped to today's number before opening.
    // A device that is gone is never replaced by another one that now holds its old number.
    if (env_.list_devices) {
        const std::string wantedName = devices_[static_cast<size_t>(output_index_ - 1)].name;
        int wantedOrdinal = 0;
        for (int i = 0; i < output_index_ - 1; ++i)
            if (devices_[static_cast<size_t>(i)].name == wantedName) ++wantedOrdinal;
        std::vector<platform::OutputDeviceInfo> listed = env_.list_devices();
        int found = 0, seen = 0;
        for (size_t i = 0; i < listed.size() && found == 0; ++i)
            if (listed[i].name == wantedName && seen++ == wantedOrdinal) found = static_cast<int>(i) + 1;
        if (found == 0) {
            failure.message = "The MIDI output \"" + wantedName + "\" is not plugged in. It was not opened. Plug it in again or choose another output.";
            return false;
        }
        bool changed = listed.size() != devices_.size() || found != output_index_;
        for (size_t i = 0; i < listed.size() && !changed; ++i)
            if (listed[i].device_id != devices_[i].device_id || listed[i].name != devices_[i].name) changed = true;
        if (changed) {
            devices_ = listed;
            output_items_.clear();
            output_items_.push_back(platform::NullMidiOutput::display_name());
            for (size_t i = 0; i < devices_.size(); ++i) output_items_.push_back(devices_[i].name);
            output_index_ = found;
            if (probe_) {   // the numbers moved: the old Direct answers belong to other devices
                std::lock_guard<std::mutex> lock(probe_->mutex);
                probe_->entries.clear();
                ++probe_->generation;
            }
            start_direct_probe();
        }
    }
    const uint32_t deviceId = devices_[static_cast<size_t>(output_index_ - 1)].device_id;
    std::string knownReason;
    if (direct_checked_ && direct_ && !direct_known_unusable(knownReason)) {
        // DD-085: try the driver's own entry point first. If this device cannot be driven that way, say so (the status
        // line) and play through standard WinMM; never switch silently.
        release_active_unless(direct_);
        plan.output = direct_;
        plan.fallback = winmm_;
        plan.device_id = deviceId;
        plan.close_first_on_fallback = active_output_ == direct_;   // what release_active_unless(winmm_) did before
        return true;
    }
    release_active_unless(winmm_);
    plan.output = winmm_;
    plan.device_id = deviceId;
    return true;
}

std::string PlayerController::opening_output_name() const
{
    if (kdmapi_checked_) return "KDMAPI";
    if (output_index_ >= 0 && static_cast<size_t>(output_index_) < output_items_.size()) return output_items_[static_cast<size_t>(output_index_)];
    return "the MIDI output";
}

// opens the selected output for `purpose`. An output whose open may take long is opened on a thread of its own;
// when it is not done within kOpenInlineWaitMilliseconds the window carries on ("Opening ...") and pump() finishes.
void PlayerController::begin_output_open(OpenPurpose purpose)
{
    std::shared_ptr<OpenJob> job = std::make_shared<OpenJob>();
    Failure failure;
    if (!plan_output_open(job->plan, failure)) {
        complete_output_open(purpose, nullptr, failure, false);
        return;
    }
    const bool mayBlock = job->plan.output->open_may_block_for(job->plan.device_id) || (job->plan.fallback && job->plan.fallback->open_may_block_for(job->plan.device_id));
    // a final reset still running (the last Stop's, in the background) or closes waiting for it: the open waits
    // for it on its own thread, never on the window's, and does those closes first.
    const bool afterReset = engine_.final_reset_running_milliseconds() != 0 || !deferred_closes_.empty();
    if (afterReset) {
        for (size_t i = 0; i < deferred_closes_.size(); ++i)
            if (deferred_closes_[i] != active_output_) job->close_first.push_back(deferred_closes_[i]);
        deferred_closes_.clear();
    }
    // (REVIEW3 A, REVIEW14 2): every open holds the engine's reset order, not only one that follows a reset: a
    // slow open (KDMAPI) may otherwise run beside a final reset of the same provider started while it opens (Stop or Seek
    // during "Opening...", a file opened meanwhile, or the window closed). On this thread it changes nothing: no reset runs.
    job->engine = engine_.core_handle();
    bool ranHere = true;
    if ((mayBlock || afterReset) && env_.services) {
        std::shared_ptr<OpenJob> body = job;
        std::function<void()> wake = env_.wake_ui;
        platform::PlatformError threadError;
        job->thread = env_.services->start_thread([body, wake]() {
            body->run();
            body->done.store(true);
            if (wake) wake();
        }, platform::ThreadPriority::Normal, "MIDI output open", threadError);
        if (job->thread) {
            ranHere = false;
            if (!job->thread->join(kOpenInlineWaitMilliseconds)) {
                open_job_ = job;
                open_purpose_ = purpose;
                open_cancelled_ = false;
                open_again_ = false;
                open_song_ = playback_song_;
                refresh();
                return;
            }
        }
    }
    if (ranHere) job->run();   // a fast output, or no thread could be started: open here as before
    keep_closes_not_done(*job);
    std::shared_ptr<platform::MidiOutput> selected = finish_output_open(*job, failure);
    complete_output_open(purpose, selected, failure, false);
}

    // closes a job did not do (it gave up waiting for a reset that hangs) wait on for the end of that reset.
void PlayerController::keep_closes_not_done(OpenJob& job)
{
    for (size_t i = 0; i < job.close_first.size(); ++i)
        if (std::find(deferred_closes_.begin(), deferred_closes_.end(), job.close_first[i]) == deferred_closes_.end())
            deferred_closes_.push_back(job.close_first[i]);
    job.close_first.clear();
}

// pump(): the open thread is done.
void PlayerController::output_open_finished()
{
    std::shared_ptr<OpenJob> job = open_job_;
    open_job_.reset();
    job->thread->join();   // it has finished its work; only the wake call can be left
    job->thread.reset();
    keep_closes_not_done(*job);
    const OpenPurpose purpose = open_purpose_;
    const bool cancelled = open_cancelled_ || (purpose != OpenPurpose::LiveFollow && playback_song_ != open_song_);
    open_song_.reset();
    if (open_again_) {   // the choice changed while it opened: what opened is closed, the new choice is opened for the same purpose
        open_again_ = false;
        if (job->used_fallback) close_output(job->plan.fallback);
        close_output(job->plan.output);
        if (active_output_ && job->uses(active_output_)) active_output_.reset();
        if (cancelled) { output_changed_since_start_ = true; refresh(); return; }
        begin_output_open(purpose);
        return;
    }
    Failure failure;
    std::shared_ptr<platform::MidiOutput> selected = finish_output_open(*job, failure);
    complete_output_open(purpose, selected, failure, cancelled);
}

// What the open was for, now that it is done (or failed before it began).
void PlayerController::complete_output_open(OpenPurpose purpose, const std::shared_ptr<platform::MidiOutput>& selected,
    Failure failure, bool cancelled)
{
    if (purpose == OpenPurpose::LiveFollow) {
        if (selected) { active_output_ = selected; live_->bind_output(selected); }
        else {
            active_output_.reset();
            live_->stop();
            message(UiMessage::Error, "MIDI In turned off", failure.message);
        }
        refresh();
        return;
    }
    if (purpose == OpenPurpose::Play) {
        if (!selected) {
            message(UiMessage::Error, "Unable to start playback", failure.message);
            refresh();
            return;
        }
        if (cancelled) {   // as after a Play and a Stop: the output stays open and is used by the next Play
            active_output_ = selected;
            refresh();
            return;
        }
        active_output_ = selected;   // open, so the player's also when the start below fails (another choice closes it)
        std::shared_ptr<engine::PlaybackSong> playbackSong = playback_song_;
        // a different output than the last start's (or one changed while stopped), or a new song on a device that
        // was kept open from the last one: the engine sends the neutral baseline first, and the chase also for a new output.
        engine_.request_clean_start(output_changed_since_start_ || last_started_output_ != selected.get(),
            last_started_song_ != playbackSong);
        // the output usually stayed open after Stop, so its own counts (late messages, sound gaps, voices) start again with this Play,
        // before its first message
        selected->restart_statistics();
        engine::EngineError error = engine_.start(playbackSong, engine_output(selected), selected_processing_mode(), selected_position_us_);
        if (!error.ok()) {
            message_explained(UiMessage::Error, "Unable to start playback", explain_engine_error(error, plain_sentence_for("Unable to start playback")));
            refresh();
            return;
        }
        engine_song_ = playbackSong;
        if (last_started_song_ != playbackSong) selected->new_song_started();   // Play too, not only an output change
        last_started_song_ = playbackSong;
        last_started_output_ = selected.get();
        output_changed_since_start_ = false;
        output_error_.clear();
        reset_live_measurements();
        refresh();
        return;
    }
    // ChangeOutput: playback stopped on the old output and goes on from the same place on the new one.
    if (!selected) {
        change_output_failed(Failure{ "Unable to change MIDI output", failure.message, false });
        return;
    }
    if (cancelled) {   // Stop pressed while the new output opened: it stays open for the next Play; MIDI In carries on with it
        active_output_ = selected;
        output_changed_since_start_ = true;
        if (live_input_on()) live_->bind_output(selected);
        refresh();
        return;
    }
    std::shared_ptr<engine::PlaybackSong> playbackSong = playback_song_;
    // Continuation: the events at the restart position were already sent on the old output (DD-007). The new device
    // has never seen the song's earlier events: it gets the baseline and the chase whatever the option says.
    engine_.request_clean_start(true, false);
    // (DD-417): in Wait mode the messages that waited at the old output go to the new one, as in every other restart.
    if (open_resume_event_index_ >= 0 && selected_processing_mode() == engine::ProcessingMode::Queue && playbackSong == engine_song_ &&
        selected_position_us_ == open_resume_position_us_)
        engine_.request_next_start_event_index(open_resume_event_index_);
    open_resume_event_index_ = -1;
    engine::EngineError error = engine_.start(playbackSong, engine_output(selected), selected_processing_mode(), selected_position_us_,
        open_start_paused_, true);
    if (!error.ok()) {
        engine_.request_next_start_event_index(-1);   // never left for a later, unrelated start
        change_output_failed(Failure{ "Unable to change MIDI output", error.message, false });
        return;
    }
    active_output_ = selected;
    engine_song_ = playbackSong;
    if (last_started_song_ != playbackSong) selected->new_song_started();   //
    last_started_song_ = playbackSong;
    last_started_output_ = selected.get();
    output_changed_since_start_ = false;
    output_error_.clear();
    reset_live_measurements();
    refresh();
}

void PlayerController::change_output_failed(const Failure& f)
{
    Failure failure = f;
    // the output now chosen has not been started: the next Play on it starts clean, also when it is another
    // device of the same output object (last_started_output_ cannot tell those apart).
    output_changed_since_start_ = true;
    // A timed-out in-process native send still owns the selected backend until
    // its worker returns; do not close that backend underneath it.
    if (!engine_.has_live_worker()) {
        if (live_input_on()) {   // MIDI In cannot play without an output; it ends before the outputs close
            live_->stop();
            failure.message += "\n\nMIDI In was turned off.";
        }
        close_output(winmm_);
        close_output(direct_);
        close_output(kdmapi_);
        close_output(null_);
        active_output_.reset();
    }
    output_error_ = failure.message;
    message(UiMessage::Error, failure.title, failure.message);
    refresh();
}

void PlayerController::release_active_unless(const std::shared_ptr<platform::MidiOutput>& keep)
{
    if (!active_output_ || active_output_ == keep) return;
    close_output(active_output_);
    active_output_.reset();   // a close that waits for a reset is dropped for the output in use; this one no longer is
}

void PlayerController::toggle_direct_winmm()
{
    direct_checked_ = !direct_checked_;
    direct_outcome_ = DirectOutcome::NotTried;
    direct_outcome_device_ = -1;
    output_setting_changed();
}

// The "Direct WinMM" checkbox (DD-085, DD-103 amended by an earlier change): whether it can be used right now, and its tooltip,
// which says in plain sentences whether Direct mode is in use, or why not, and what the user can do.
namespace {

// The path description of the direct output reads "Direct WinMM driver access: <driver file> (tested driver)" or
// "... (unverified driver: not tested)". Returns the driver file name (empty if the text has another form).
std::string direct_driver_name(const std::string& description, bool& tested)
{
    const std::string prefix = "Direct WinMM driver access: ";
    tested = description.find("(tested driver)") != std::string::npos;
    if (description.compare(0, prefix.size(), prefix) != 0) return std::string();
    std::string name = description.substr(prefix.size());
    const size_t open = name.find(" (");
    if (open != std::string::npos) name.erase(open);
    return name;
}

} // namespace

void PlayerController::direct_status(bool& enabled, std::string& tooltip) const
{
    enabled = false;
    tooltip.clear();
    if (!direct_) {
        tooltip = "Direct mode is not available on this computer.";
        return;
    }
    const std::string keepsTick = direct_checked_ ? " The tick stays and works again as soon as that changes." : std::string();
    if (kdmapi_checked_) {
        tooltip = "Direct mode is not in use. KDMAPI is ticked, and KDMAPI already sends the notes straight to the synthesizer. "
            "Untick KDMAPI if you want to use Direct WinMM instead." + keepsTick;
        return;
    }
    if (output_index_ == 0) {
        tooltip = "Direct mode is not in use. The output is None, which plays no sound. Choose a MIDI device in the list to use Direct WinMM." + keepsTick;
        return;
    }
    const bool sameDevice = direct_outcome_device_ == output_index_;
    std::string probeReason;
    if (direct_known_unusable(probeReason)) {
        // R1: found when the output was selected (no Play needed): greyed out, tick kept
        while (!probeReason.empty() && (probeReason[probeReason.size() - 1] == '.' || probeReason[probeReason.size() - 1] == ' ')) probeReason.erase(probeReason.size() - 1);
        if (!probeReason.empty() && probeReason[0] >= 'a' && probeReason[0] <= 'z') probeReason[0] = static_cast<char>(probeReason[0] - 'a' + 'A');
        const std::string device = static_cast<size_t>(output_index_) < output_items_.size() ? output_items_[static_cast<size_t>(output_index_)] : std::string("this device");
        tooltip = "Direct mode cannot be used with " + device + ". " + (probeReason.empty() ? std::string() : probeReason + ". ") +
            "This box is greyed out for this output. To use Direct mode, choose another output." +
            (direct_checked_ ? " The notes play through Windows as usual. The tick stays and works again as soon as you choose another output." : std::string());
        return;
    }
    if (!direct_checked_) {
        enabled = true;
        tooltip = "Direct mode is off. Tick this box to send the notes straight to the synthesizer's driver instead of through Windows. "
            "On Windows 8 and later this is much faster, so big files are less likely to fall behind. "
            "It does not work with Windows' own synthesizer or the MIDI Mapper. "
            "This choice is remembered for the next time you start the program.";
        return;
    }
    if (sameDevice && direct_outcome_ == DirectOutcome::InUse && direct_ && direct_->driver_stopped_answering()) {
        // DD-094: a reset or close did not return in time; the driver is not called again in this session
        enabled = true;
        tooltip = "Direct mode has stopped. The synthesizer's driver did not answer when it was asked to stop, so this program does not call it again. "
            "The next playback uses Windows as usual. Restart the program to use Direct mode with this driver again.";
        return;
    }
    if (sameDevice && direct_outcome_ == DirectOutcome::InUse) {
        enabled = true;
        bool tested = false;
        const std::string driver = direct_driver_name(direct_outcome_text_, tested);
        tooltip = "Direct mode is in use. The notes go straight to " + (driver.empty() ? std::string("the synthesizer's driver") : "the driver " + driver) + ". " +
            (tested ? "This driver has been tested with this program. " : "This driver has not been tested with this program, so listen for anything that sounds wrong. ") +
            "Untick this box to go back to the normal way through Windows.";
        return;
    }
    if (sameDevice && direct_outcome_ == DirectOutcome::Unavailable) {
        std::string reason = direct_outcome_text_;
        while (!reason.empty() && (reason[reason.size() - 1] == '.' || reason[reason.size() - 1] == ' ')) reason.erase(reason.size() - 1);
        if (!reason.empty() && reason[0] >= 'a' && reason[0] <= 'z') reason[0] = static_cast<char>(reason[0] - 'a' + 'A');
        const std::string device = static_cast<size_t>(output_index_) < output_items_.size() ? output_items_[static_cast<size_t>(output_index_)] : std::string("this device");
        tooltip = "Direct mode is not in use for " + device + ". " + (reason.empty() ? std::string() : reason + ". ") +
            "The notes play through Windows as usual, and this box is greyed out for this output. "
            "To try again, choose another output and then this one. To turn Direct mode off, choose another output first.";
        return;
    }
    enabled = true;
    tooltip = "Direct mode is on. The program checks the selected device when you press Play. "
        "If the device cannot be used this way, the notes play through Windows as usual and this box tells you why.";
}

void PlayerController::set_kdmapi(bool checked)
{
    if (kdmapi_checked_ == checked) return;
    kdmapi_checked_ = checked;
    output_setting_changed();
}

void PlayerController::kdmapi_provider_changed()
{
    if (!kdmapi_) return;   // never created: nothing was opened with the old provider
    if (open_job_ && open_job_->uses(kdmapi_)) { open_again_ = true; refresh(); return; }   // reopened when it is done
    const PlaybackState state = engine_.state();
    const bool songActive = state == PlaybackState::Playing || state == PlaybackState::Paused;
    // Not in use by a running song or by MIDI In: close the stream now (the output keeps a stream open after Stop). In use: the output change below does it.
    if (!songActive && !engine_.has_live_worker() && !(kdmapi_checked_ && live_input_on())) {
        close_output(kdmapi_);
        if (active_output_ == kdmapi_) active_output_.reset();   // as in release_active_unless
    }
    if (kdmapi_checked_) output_setting_changed();
}

void PlayerController::select_output(int index)
{
    ensure_devices();
    if (!awaited_device_.empty() && index == static_cast<int>(output_items_.size())) return;   // the placeholder itself: nothing changes
    if (index < 0 || index >= static_cast<int>(output_items_.size())) return;
    awaited_device_.clear();   // another output was picked: the placeholder goes
    gone_seen_ = false;
    remembered_output_name_ = output_items_[static_cast<size_t>(index)];   // also when it is the device already shown
    if (index == output_index_) return;
    output_index_ = index;
    if (probe_ && direct_ && direct_->driver_stopped_answering()) {
        // DD-094: a driver that stopped answering counts as not usable: ask again, the check skips it
        std::lock_guard<std::mutex> lock(probe_->mutex);
        probe_->entries.clear();
        ++probe_->generation;
    }
    start_direct_probe();   // R1
    output_setting_changed();
}

void PlayerController::select_output_shown(int row, const std::vector<std::string>& shown)
{
    ensure_devices();
    if (row < 0 || static_cast<size_t>(row) >= shown.size()) return;
    if (row == 0) { select_output(0); return; }   // None is always the first
    const std::string& name = shown[static_cast<size_t>(row)];
    int ordinal = 0;
    for (int i = 1; i < row; ++i) if (shown[static_cast<size_t>(i)] == name) ++ordinal;
    for (size_t i = 1, seen = 0; i < output_items_.size(); ++i)
        if (output_items_[i] == name && static_cast<int>(seen++) == ordinal) { select_output(static_cast<int>(i)); return; }
    // Not listed: the "(unplugged)" row, or the device it stands for, is what is selected already.
    const std::string mark = " (unplugged)";
    if (name == awaited_device_ || (name.size() > mark.size() && name.compare(name.size() - mark.size(), mark.size(), mark) == 0)) return;
    message(UiMessage::Warning, "MIDI output removed", "The MIDI output \"" + name + "\" is no longer available, so it was not chosen.");
}

void PlayerController::output_setting_changed()
{
    if (switching_output_) return;
    if (open_job_) {   // an output is still opening: when it is done, it is closed and the new choice opened instead
        open_again_ = true;
        output_changed_since_start_ = true;
        refresh();
        return;
    }
    PlaybackState previousState = engine_.state();
    if (previousState != PlaybackState::Playing && previousState != PlaybackState::Paused) {
        output_changed_since_start_ = true;   // the next Play sends the new device the song's state
        if (live_input_on()) {   // MIDI In follows the new output choice
            // the live engine stops sending first; closing the output underneath its worker crashed the
            // driver (Direct WinMM ticked while MIDI was arriving). Arriving MIDI is held until it is bound again.
            live_->detach_output();
            if (active_output_) close_output(active_output_);
            active_output_.reset();
            begin_output_open(OpenPurpose::LiveFollow);   // binds it when open (pump() for a slow one)
            return;
        }
        // DD-111: the direct output stays open after Stop; a change of device or path while stopped closes it now (it
        // would otherwise stay open until the next Play). Not while a timed-out playback's last call is still running.
        if (direct_ && !engine_.has_live_worker()) {
            close_output(direct_);
            if (active_output_ == direct_) active_output_.reset();   // as in release_active_unless
        }
        return;
    }

    apply_tempo_if_due(true);
    PlaybackSnapshot before = engine_.snapshot();
    int64_t restartPosition = before.intended_timeline_microseconds;
    switching_output_ = true;
    Failure failure;
    bool failed = false;
    try {
        engine::EngineError error = engine_.stop();
        if (!error.ok()) throw Failure{ "Unable to change MIDI output", error.message, is_timeout(error) };
        if (live_input_on()) live_->detach_output();   // nothing may still send to the output being closed
        close_output(active_output_);
        active_output_.reset();
        selected_position_us_ = restartPosition;
        reset_live_measurements();
    }
    catch (const Failure& f) {
        failed = true;
        failure = f;
    }
    if (failed) {
        switching_output_ = false;
        change_output_failed(failure);
        return;
    }
    // the new output opens (off the window thread when it may be slow); playback goes on from restartPosition
    // (selected_position_us_) when it is open.
    open_start_paused_ = previousState == PlaybackState::Paused;
    open_resume_event_index_ = engine_.resume_event_index();
    open_resume_position_us_ = restartPosition;
    begin_output_open(OpenPurpose::ChangeOutput);
    switching_output_ = false;
}

// (Android): playback stopped with an output failure and the front end says the device was unplugged (a failing cable
// is not this). No error: the output becomes None and playback goes on from the position where it froze, the way a live output
// change carries on (the events at that position were already sent; the controls and options stay). The remembered output setting
// is not touched. Returns false when the failure is to be reported as usual.
bool PlayerController::continue_on_none_after_unplug()
{
    // (REVIEW14 6): an output change is opening: its end starts playback; starting on None here too would start twice.
    if (!env_.output_unplugged || output_index_ <= 0 || switching_output_ || !playback_song_ || open_job_) return false;
    const PlaybackState state = engine_.state();
    if (state == PlaybackState::Playing || state == PlaybackState::Paused || engine_.has_live_worker()) return false;
    if (!env_.output_unplugged()) return false;
    PlaybackSnapshot before = engine_.snapshot();
    const int64_t restartPosition = before.intended_timeline_microseconds;
    switching_output_ = true;
    const std::string lostName = (env_.show_unplugged_placeholder && static_cast<size_t>(output_index_) < output_items_.size()) ? output_items_[static_cast<size_t>(output_index_)] : std::string();
    const int lostIndex = output_index_;
    output_index_ = 0;
    gone_seen_ = false;
    awaited_device_ = lostName;
    awaited_ordinal_ = 0;
    for (int i = 0; !lostName.empty() && i < lostIndex - 1 && static_cast<size_t>(i) < devices_.size(); ++i)
        if (devices_[static_cast<size_t>(i)].name == lostName) ++awaited_ordinal_;   //
    if (!lostName.empty() && lostIndex > 0 && static_cast<size_t>(lostIndex - 1) < devices_.size()) {   // the gone device leaves the list; the placeholder takes its place in the view
        devices_.erase(devices_.begin() + (lostIndex - 1));
        output_items_.erase(output_items_.begin() + lostIndex);
    }
    bool ok = false;
    try {
        engine_.stop();   // the run is over; the dead device may refuse the final silence: nothing to report for that
        if (live_input_on()) live_->detach_output();   // nothing may still send to the output being closed
        close_output(active_output_);
        active_output_.reset();
        selected_position_us_ = restartPosition;
        reset_live_measurements();
        Failure openFailure;
        std::shared_ptr<platform::MidiOutput> replacement = open_selected_output(openFailure);
        if (replacement) {
            std::shared_ptr<engine::PlaybackSong> playbackSong = playback_song_;
            engine_.request_clean_start(true, false);   // the None output has nothing to chase; a device later may
            engine::EngineError error = engine_.start(playbackSong, engine_output(replacement), selected_processing_mode(),
                restartPosition, false, true);
            if (error.ok()) {
                active_output_ = replacement;
                engine_song_ = playbackSong;
                last_started_song_ = playbackSong;
                last_started_output_ = replacement.get();
                output_changed_since_start_ = true;   // the device that comes back needs the song's state again
                output_error_.clear();
                reset_live_measurements();
                ok = true;
            }
        }
    }
    catch (const Failure&) {
    }
    if (!ok) {
        if (!engine_.has_live_worker()) {
            if (live_input_on()) live_->stop();   // MIDI In ends before the outputs it sends to are closed
            close_output(winmm_);
            close_output(direct_);
            close_output(kdmapi_);
            close_output(null_);
            active_output_.reset();
        }
        awaited_device_.clear();
        output_error_ = "The MIDI output was unplugged and playback could not continue.";
        message(UiMessage::Error, "Unable to change MIDI output", output_error_);
    }
    switching_output_ = false;
    refresh();
    return true;
}

// ------------------------------------------------------------------ transport

void PlayerController::play_clicked()
{
    if (open_job_) { refresh(); return; }   // the output is still opening; playback starts when it is open
    apply_tempo_if_due(true);   // a waiting tempo change goes over before the transport changes
    PlaybackState state = engine_.state();
    if (state == PlaybackState::Playing) {
        engine::EngineError error = engine_.pause();
        if (!error.ok()) {
            output_error_ = error.message;
            restart_live_measurement_windows();
            refresh();
            engine_failed(error, is_timeout(error) ? "Unable to pause MIDI output safely" : "Unable to pause playback");
            return;
        }
        restart_live_measurement_windows();
        refresh();
        return;
    }
    if (state == PlaybackState::Paused) {
        engine_.resume();
        restart_live_measurement_windows();
        refresh();
        return;
    }
    if (!song_) {
        message(UiMessage::Information, "No MIDI file", "Open a MIDI file first.");
        return;
    }
    if (song_->store.count() == 0) {   // a file opened only for its details
        message(UiMessage::Information, "Nothing to play",
            "This file has no notes or other events to play. Analysis and the file information still show its details.");
        return;
    }
    if (is_unsupported_forward_queue_selection()) {
        message(UiMessage::Information, kForwardQueuePolicyTitle, kForwardQueuePolicyText);
        return;
    }
    ensure_devices();
    if (!kdmapi_checked_ && output_index_ != 0 && output_index_ - 1 >= static_cast<int>(devices_.size())) {
        message(UiMessage::Warning, "No MIDI output", "No Windows MIDI output device is available.");
        return;
    }
    // a finished song stands at its last event, which can be before the file's end (a Seek leaves Completed).
    if (state == PlaybackState::Completed || selected_position_us_ >= song_->duration_us) selected_position_us_ = 0;
    // DD-094: after a Stop that timed out, the previous playback's last output call is still running. Opening the output
    // now would reset and close (and reopen) it underneath that call, which can hang a driver; wait until it returns.
    // the usual case is a slow synth finishing the last Stop's reset in the background (SnappySynth with a big
    // SoundFont: 3-4 s); Play then starts by itself when it is done (pump()). Only one that never ends is reported.
    if (engine_.has_live_worker()) {
        const int64_t resetMs = engine_.final_reset_running_milliseconds();   // 0: not a reset (a send that timed out, DD-094)
        // a worker past its exit point with no reset running is only about to release itself (a busy PC can
        // hold it there after its reset): Play waits for that release (the engine wakes pump()), it is not DD-094's case.
        if ((resetMs > 0 && resetMs < engine::EngineCore::kFinalResetHungMilliseconds) ||
            (resetMs == 0 && engine_.worker_past_exit_point())) {
            play_after_stop_pending_ = true;
            refresh();
            return;
        }
        message(UiMessage::Warning, "MIDI output is still stopping",
            "The MIDI output is still busy with the end of the last playback. Press Play again in a moment.");
        refresh();
        return;
    }
    // MIDI In on: the output is already open and in use by the live engine; use it as it is (opening it again would
    // reset and close it underneath the live engine).
    if (live_input_on()) {
        Failure failure;
        std::shared_ptr<platform::MidiOutput> selected = live_->real_output();
        complete_output_open(OpenPurpose::Play, selected, failure, false);
        return;
    }
    // a slow output (a KDMAPI provider loading its SoundFont) opens off the window thread; playback starts when
    // it is open (pump()).
    begin_output_open(OpenPurpose::Play);
}

void PlayerController::output_became_ready()
{
    engine_.rechase_output();
    refresh();
}

void PlayerController::stop_clicked()
{
    play_after_stop_pending_ = false;   // a Play still waiting for the last reset is called off
    if (open_job_ && open_purpose_ != OpenPurpose::LiveFollow) open_cancelled_ = true;   // and one waiting for its output
    apply_tempo_if_due(true);
    engine::EngineError error = engine_.stop();
    if (!error.ok()) {
        output_error_ = error.message;
        restart_live_measurement_windows();
        refresh();
        engine_failed(error, is_timeout(error) ? "Unable to stop MIDI output safely" : "Unable to stop playback");
        return;
    }
    selected_position_us_ = 0;
    restart_live_measurement_windows();
    refresh();
}

void PlayerController::seek_by(int64_t deltaUs) { perform_seek(selected_position_us_ + deltaUs); }
void PlayerController::seek_to(int64_t targetUs) { perform_seek(targetUs); }

void PlayerController::analysis_seek(int64_t targetUs)
{
    PlaybackState before = engine_.state();
    perform_seek(targetUs);
    if (before == PlaybackState::Paused && engine_.state() == PlaybackState::Paused) {
        engine_.resume();
        restart_live_measurement_windows();
        refresh();
    }
}

void PlayerController::perform_seek(int64_t targetMicroseconds)
{
    if (!song_) return;
    apply_tempo_if_due(true);   // the part after the target plays at the number shown
    targetMicroseconds = std::max<int64_t>(0, std::min<int64_t>(song_->duration_us, targetMicroseconds));
    if (engine_song_ == playback_song_) {
        engine::EngineError error = engine_.seek(targetMicroseconds);
        if (!error.ok()) {
            output_error_ = error.message;
            PlaybackSnapshot stopped = engine_.snapshot();
            selected_position_us_ = stopped.intended_timeline_microseconds;
            restart_live_measurement_windows();
            refresh();
            engine_failed(error, is_timeout(error) ? "Unable to seek safely" : "Unable to seek");
            return;
        }
    }
    selected_position_us_ = targetMicroseconds;
    open_resume_event_index_ = -1;
    reset_live_measurements();
    if (active_output_) active_output_->restart_statistics();   // the output's own counts (late messages, sound gaps) start again with the rest
    refresh();
}

void PlayerController::reset_statistics_clicked()
{
    engine_.reset_statistics();
    reset_live_measurements();
    if (active_output_) active_output_->restart_statistics();   // (a front end may still reset more, e.g. the level peak)
    refresh();
}

void PlayerController::reset_live_measurements()
{
    effective_speed_.reset();
    output_rate_.reset();
    last_dropped_events_ = 0;
    overflow_visible_until_us_ = 0;
}

void PlayerController::restart_live_measurement_windows()
{
    effective_speed_.reset();
    output_rate_.restart_window();   // the dropped count goes on, so what was dropped before is not shown as dropped now
    overflow_visible_until_us_ = 0;
}

void PlayerController::set_effective_speed_window(int64_t microseconds)
{
    if (!effective_speed_.set_window(microseconds)) return;
    refresh();
}

// ------------------------------------------------------------------ statistics (RefreshStatistics)

// "MIDIBottleneck's statistics group would also represent the MIDI In notes", review gap
// step 1): keys that sounded on MIDI In's own engine while "Live notes skip the song's queue" was off (no song run took
// them: stopped, paused, ended, Preserve playback queue on) are counted in the song's Statistics, from the song's last
// statistics reset (Play, Seek, load, Reset) on. Keys a song run took are already in the song engine's own figures and
// never reach MIDI In's engine, so nothing is counted twice.
void PlayerController::add_shared_live_counts(PlaybackSnapshot& snapshot)
{
    const SharedLiveCounts now = live_ ? live_->shared_counts() : SharedLiveCounts();
    if (snapshot.statistics_epoch != shared_live_epoch_) {
        shared_live_epoch_ = snapshot.statistics_epoch;
        shared_live_base_ = now;
    }
    int64_t gained[SharedLiveCounts::kFields];
    for (int i = 0; i < SharedLiveCounts::kFields; ++i) gained[i] = std::max<int64_t>(0, now.field[i] - shared_live_base_.field[i]);
    snapshot.processed_events += gained[0];
    snapshot.dropped_events += gained[1];
    snapshot.gate_filtered_events += gained[2];
    snapshot.musical_limit_rejected_attacks += gained[3];
    snapshot.musical_limit_suppressed_releases += gained[4];
    snapshot.output_rate_rejected_attacks += gained[5];
    snapshot.output_rate_suppressed_releases += gained[6];
    snapshot.output_rate_rejected_other_messages += gained[7];
}

namespace {
// row 2: the text a memo holds when its inputs are the ones it was made from, else the text made now (and kept).
// With MIDIBN_VERIFY_STAT_MEMO (a test build) the text is also made the old way every time and the first difference aborts.
template <class MemoT, class Make>
const std::string& memo_text(MemoT& m, const decltype(MemoT::key)& key, Make make)
{
    if (!m.has || m.key != key) {
        m.text = make();
        m.key = key;
        m.has = true;
    }
#ifdef MIDIBN_VERIFY_STAT_MEMO
    if (m.text != make()) { std::fprintf(stderr, "STAT MEMO MISMATCH: kept \"%s\" fresh \"%s\"\n", m.text.c_str(), make().c_str()); std::abort(); }
#endif
    return m.text;
}
int64_t double_bits(double v)
{
    int64_t b;
    std::memcpy(&b, &v, sizeof b);
    return b;
}
} // namespace

void PlayerController::refresh()
{
    // the window's update timer runs refresh(), not pump(): a final reset that has run too long is reported by pump().
    if (!final_reset_hung_reported_ && env_.wake_ui &&
        engine_.final_reset_running_milliseconds() >= engine::EngineCore::kFinalResetHungMilliseconds)
        env_.wake_ui();
    if (constructed_) ensure_devices();   // DD-057: the constructor's own refresh() leaves a deferred listing alone
    if (live_ && live_->running()) {   // MIDI In: same settings as the song's engine; problems as a message
        live_->maintain(engine_, selected_processing_mode());
        const std::string problem = live_->take_problem();
        if (!problem.empty()) message(UiMessage::Warning, "MIDI In", problem);
    }
    update_load_status();
    apply_tempo_if_due(false);   // a change that had to wait for its 50 ms (set_tempo_percent)
    // a drag value still waiting is given over when playback no longer needs a restart for it, or after half a
    // second without a step (a drag whose end the window did not report)
    if (queue_drag_pending_ && (!queue_value_restarts() ||
            clock_microseconds() - queue_drag_at_us_ >= kQueueDragSettleMicroseconds))
        commit_queue_drag();
    if (rate_drag_pending_ && (!rate_value_restarts() || clock_microseconds() - rate_drag_at_us_ >= kQueueDragSettleMicroseconds))
        commit_rate_drag();
    if (!notice_.empty() && clock_microseconds() - notice_at_us_ >= kNoticeMicroseconds) { notice_.clear(); notice_detail_.clear(); }
    PlaybackSnapshot snapshot = engine_.snapshot();
    const int64_t songProcessed = snapshot.processed_events;   // the effective speed follows the song alone
    add_shared_live_counts(snapshot);   //
    if (!timeline_dragging_ && snapshot.state != PlaybackState::Stopped)
        selected_position_us_ = snapshot.intended_timeline_microseconds;
    int64_t sampleTime = clock_microseconds();
    bool synchronized = snapshot.processing_mode != ProcessingMode::PerNoteIntervalGate &&
        snapshot.processing_mode != ProcessingMode::DelayedNoteOff &&
        snapshot.processing_mode != ProcessingMode::NoteAttackLimit &&
        snapshot.processing_mode != ProcessingMode::OutputRateLimit &&
        snapshot.outstanding_events == 0 && snapshot.current_lag_microseconds == 0 &&
        snapshot.last_dispatched_timeline_microseconds <= snapshot.intended_timeline_microseconds;
    std::optional<double> speed;
    std::optional<double> outputRate;
    if (snapshot.state == PlaybackState::Playing) {
        speed = effective_speed_.add(snapshot.playback_microseconds, snapshot.intended_timeline_microseconds,
            snapshot.effective_speed_frontier_microseconds, songProcessed, synchronized, sampleTime);
        outputRate = output_rate_.add(snapshot.processed_events, sampleTime);
    }
    const format::NumberCulture& culture = env_.culture;
    bool gate = per_note_gate_ || delayed_note_off_ || note_attack_limit_ || output_rate_limit_;
    std::string configuredRate;
    if (per_note_gate_) configuredRate = format::format_per_note_frame_rate(engine_.processing_microseconds(), compact_, culture);
    else if (delayed_note_off_)
        configuredRate = format::format_delayed_note_off_duration(engine_.processing_microseconds(), compact_, culture);
    else if (note_attack_limit_)
        configuredRate = format::format_note_start_limit(engine_.events_per_second(), compact_, culture);
    else if (output_rate_limit_)
        configuredRate = format::format_output_rate_limit(engine_.events_per_second(),
            snapshot.output_rate_safety_soft_excess, compact_, culture);
    else
        configuredRate = format::format_maximum_rate(snapshot, output_rate_.maximum_observed(), compact_, culture);
    statistics_.per_note_gate = gate;
    int64_t totalDropped = format::total_dropped_events(snapshot);
    if (totalDropped > last_dropped_events_) overflow_visible_until_us_ = sampleTime + 800000;
    last_dropped_events_ = totalDropped;
    const char* slash = compact_ ? kThinSlash : " / ";
    // row 2: each figure's text is made again only when what it is made from changed (see StatMemo).
    StatMemo& memo = stat_memo_;
    if (!memo.valid || memo.compact != compact_ || memo.culture.decimal_separator != culture.decimal_separator ||
        memo.culture.group_separator != culture.group_separator) {
        memo = StatMemo();
        memo.valid = true;
        memo.compact = compact_;
        memo.culture = culture;
    }
    statistics_.values[0] = memo_text(memo.time, {snapshot.intended_timeline_microseconds, snapshot.last_dispatched_timeline_microseconds}, [&] {
        return format::format_time(snapshot.intended_timeline_microseconds) + slash +
            format::format_time(snapshot.last_dispatched_timeline_microseconds); });
    statistics_.values[1] = memo_text(memo.queue, {snapshot.outstanding_events, snapshot.maximum_queue_length, snapshot.virtual_queue_active ? 1 : 0}, [&] {
        return format::format_n0(snapshot.outstanding_events, culture) + slash +
            format::format_n0(snapshot.maximum_queue_length, culture) +
            (snapshot.virtual_queue_active ? (compact_ ? " actual" : " actual backlog") : ""); });
    statistics_.values[2] = configuredRate;
    const std::array<int64_t, 2> rateKey = {outputRate.has_value() ? 1 : 0, outputRate.has_value() ? double_bits(*outputRate) : 0};
    statistics_.values[3] = memo_text(memo.output_rate_cell, rateKey, [&] {
        return compact_ && outputRate.has_value()
            ? format::format_n(*outputRate, 0, culture) + " events/s"
            : format::format_output_rate(outputRate, culture); });
    output_rate_text_ = memo_text(memo.output_rate_plain, rateKey, [&] { return format::format_output_rate(outputRate, culture); });
    const std::array<int64_t, 2> speedKey = {speed.has_value() ? 1 : 0, speed.has_value() ? double_bits(*speed) : 0};
    effective_speed_text_ = memo_text(memo.speed, speedKey, [&] { return format::format_effective_speed(speed, culture); });
    statistics_.values[4] = memo_text(memo.event_counts, {snapshot.processed_events, totalDropped}, [&] {
        return format::format_event_counts(snapshot, compact_, culture); });
    statistics_.values[5] = effective_speed_text_;   // (the same text: format_effective_speed(speed, culture))
    statistics_.values[6] = memo_text(memo.max_lag, {snapshot.maximum_lag_microseconds}, [&] {
        return format::format_lag_milliseconds(snapshot.maximum_lag_microseconds, culture); });
    statistics_.values[7] = memo_text(memo.cur_lag, {snapshot.current_lag_microseconds}, [&] {
        return format::format_lag_milliseconds(snapshot.current_lag_microseconds, culture); });
    statistics_.queue_limited = queue_check_ && !gate;
    statistics_.age_pressure = queue_age_limit_enabled_;
    statistics_.virtual_queue = snapshot.virtual_queue_active;
    statistics_.occupied = queue_age_limit_enabled_ ? snapshot.queue_age_microseconds
        : snapshot.virtual_queue_active ? snapshot.virtual_outstanding_events : snapshot.outstanding_events;
    statistics_.limit = queue_age_limit_enabled_ ? snapshot.queue_age_limit_microseconds : queue_value_.value;
    statistics_.overflow_pulse = sampleTime < overflow_visible_until_us_;
    statistics_.speed_window_description = memo_text(memo.speed_window, {effective_speed_.window_microseconds()}, [&] {
        return format::describe_speed_window(effective_speed_.window_microseconds(), culture); });
    last_statistics_state_ = snapshot.state;
}

bool PlayerController::needs_periodic_refresh()
{
    return loading_ || play_after_stop_pending_ || open_job_ || engine_.final_reset_running_milliseconds() != 0 ||
        engine_.state() == PlaybackState::Playing || (live_ && live_->running());
}

// ------------------------------------------------------------------ file and load

void PlayerController::open_button_clicked(bool& wantsDialog)
{
    wantsDialog = false;
    if (loading_) {
        cancel_load();
        return;
    }
    wantsDialog = true;
}

void PlayerController::open_file(const std::string& pathUtf8) { begin_load(pathUtf8); }

void PlayerController::load_cleared_presentation()
{
    loading_file_text_.clear();
    load_overall_permille_ = load_stage_permille_ = 0;
    load_status_text_.clear();
}

// another MIDI file of the loaded ZIP file ("Songs in this zip"); loads like opening a file.
void PlayerController::open_zip_song(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= zip_songs_.size() || file_path_.empty()) return;
    const std::string path = file_path_, member = zip_songs_[static_cast<size_t>(index)].name;
    begin_load(path, member, -1, std::string(), index);
}

std::string PlayerController::zip_song_label(int index) const
{
    if (index < 0 || static_cast<size_t>(index) >= zip_songs_.size()) return std::string();
    const zip::MidiMember& m = zip_songs_[static_cast<size_t>(index)];
    const int64_t kb = static_cast<int64_t>((m.size + 1023) / 1024);
    return m.name + "  (" + format::format_n0(kb, env_.culture) + " KB)";
}

namespace {

const size_t kMenuNameCharacters = 80;
const char kEllipsis[] = "\xE2\x80\xA6";

struct MenuName {
    std::string text;
    std::vector<size_t> at;   // where each character starts, then the end
    explicit MenuName(const std::string& label) : text(label)
    {
        for (char& ch : text) if (static_cast<unsigned char>(ch) < 0x20) ch = ' ';   // a tab or a line break would split a menu's line
        for (size_t i = 0; i < text.size(); ++i) if (i == 0 || (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) at.push_back(i);
        at.push_back(text.size());
    }
    size_t size() const { return at.size() - 1; }
    std::string part(size_t from, size_t to) const { return text.substr(at[from], at[to] - at[from]); }
    std::string shortened(size_t width) const   // the start, an ellipsis and the end
    {
        if (size() <= width) return text;
        const size_t head = width / 2;
        return part(0, head) + kEllipsis + part(size() - (width - 1 - head), size());
    }
};

// The names in group are long and look the same when shortened: shows the start, the part from just before the first place where
// they are not all the same, and the end. Names that still look the same are taken as a smaller group of their own.
void keep_differing_part(const std::vector<MenuName>& names, const std::vector<size_t>& group, std::vector<std::string>& shown, int rounds)
{
    const std::string& first = names[group[0]].text;
    size_t same = first.size();
    for (const size_t g : group) {
        const std::string& other = names[g].text;
        size_t n = 0;
        while (n < same && n < other.size() && other[n] == first[n]) ++n;
        same = n;
    }
    const std::vector<size_t>& at = names[group[0]].at;
    const size_t differs = static_cast<size_t>(std::upper_bound(at.begin(), at.end(), same) - at.begin()) - 1;   // at least 40
    const size_t third = (kMenuNameCharacters - 2) / 3, before = 6;
    std::map<std::string, std::vector<size_t>> alike;
    for (const size_t g : group) {
        const MenuName& name = names[g];
        const size_t end = name.size() - third, from = std::min(differs - before, end - third);
        shown[g] = name.part(0, third) + kEllipsis + name.part(from, from + third) + (from + third < end ? kEllipsis : "") + name.part(end, name.size());
        alike[shown[g]].push_back(g);
    }
    if (rounds <= 1) return;
    for (const auto& a : alike) if (a.second.size() > 1 && a.second.size() < group.size()) keep_differing_part(names, a.second, shown, rounds - 1);
}

} // namespace

std::vector<std::string> song_menu_names(const std::vector<std::string>& labels)
{
    std::vector<MenuName> names;
    std::vector<std::string> shown;
    std::map<std::string, std::vector<size_t>> alike;
    for (const std::string& label : labels) {
        names.emplace_back(label);
        shown.push_back(names.back().shortened(kMenuNameCharacters));
        if (names.back().size() > kMenuNameCharacters) alike[shown.back()].push_back(shown.size() - 1);
    }
    const auto different = [&](const std::vector<size_t>& group) {   // names that are the same in full stay the same
        for (const size_t g : group) if (labels[g] != labels[group[0]]) return true;
        return false;
    };
    for (const auto& a : alike) if (different(a.second)) keep_differing_part(names, a.second, shown, 8);
    alike.clear();
    for (size_t i = 0; i < shown.size(); ++i) alike[shown[i]].push_back(i);
    for (const auto& a : alike) {
        if (!different(a.second)) continue;
        for (const size_t g : a.second) {
            const std::string number = " (song " + std::to_string(g + 1) + ")";
            shown[g] = names[g].shortened(kMenuNameCharacters - number.size()) + number;
        }
    }
    return shown;
}

std::string PlayerController::listed_songs_title() const
{ return zip_songs_.size() > 1 ? "Songs in this zip" : "Songs in this file"; }

void PlayerController::open_listed_song(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= listed_songs_.size() || file_path_.empty()) return;
    const ListedSong wanted = listed_songs_[static_cast<size_t>(index)];
    const std::string path = file_path_;
    // zip_song_name_ also for a ZIP file with one MIDI file; empty when it is not a ZIP file.
    const std::string member = wanted.zip_index >= 0 ? zip_songs_[static_cast<size_t>(wanted.zip_index)].name : zip_song_name_;
    const std::string name = wanted.sequence >= 0 ? sequence_names_[static_cast<size_t>(wanted.sequence)] : std::string();
    begin_load(path, member, wanted.sequence, name, wanted.zip_index);
}

void PlayerController::list_songs()
{
    listed_songs_.clear();
    listed_song_index_ = -1;
    sequence_names_ = sequence_names(song_->sequences);   // empty unless a format 2 file with several songs is loaded
    const size_t files = std::max<size_t>(1, zip_songs_.size());
    for (size_t f = 0; f < files; ++f) {
        ListedSong entry;
        entry.zip_index = zip_songs_.empty() ? -1 : static_cast<int>(f);
        const bool loaded = entry.zip_index == zip_song_index_;   // both -1 without a list of a ZIP file's songs
        if (!loaded || sequence_names_.empty()) {
            if (zip_songs_.empty()) break;   // one song: nothing to choose
            entry.label = valid_utf8(zip_song_label(entry.zip_index));
            if (loaded) listed_song_index_ = static_cast<int>(listed_songs_.size());
            listed_songs_.push_back(entry);
            continue;
        }
        for (size_t s = 0; s < sequence_names_.size(); ++s) {
            entry.sequence = static_cast<int>(s);
            entry.label = (zip_songs_.empty() ? std::string() : valid_utf8(zip_songs_[f].name) + ": ") + sequence_names_[s];
            if (entry.sequence == song_->sequence_index) listed_song_index_ = static_cast<int>(listed_songs_.size());
            listed_songs_.push_back(entry);
        }
    }
    std::vector<std::string> labels;
    for (const ListedSong& s : listed_songs_) labels.push_back(s.label);
    const std::vector<std::string> names = song_menu_names(labels);
    for (size_t i = 0; i < names.size(); ++i) listed_songs_[i].menu_name = names[i];
}

void PlayerController::begin_load(const std::string& path, const std::string& zipMember, int sequence, const std::string& shownName, int zipIndex)
{
    if (path.empty()) return;
    cancel_load();
    unload_current_song();
    notice_.clear();
    notice_detail_.clear();
    auto job = std::make_shared<LoadJob>();
    job->generation = ++load_generation_;
    job->path = path;
    job->zip_member = zipMember;
    job->zip_member_index = zipIndex;
    job->sequence = sequence;
    if (env_.create_answer_event) job->answer_event = env_.create_answer_event();
    platform::PlatformError threadError;
    std::function<void()> wake = env_.wake_ui;
    platform::FileSystem* files = env_.files;
    std::shared_ptr<platform::FileSystem> filesOwner = env_.files_owner;   // alive while this loader runs
    int pointerSize = env_.pointer_size;
    int64_t warningBytes = env_.memory_warning_bytes;
    bool forcePreflight = force_preflight_for_tests_, forceWarning = force_warning_for_tests_;
    std::shared_ptr<LoadJob> body = job;
    loading_ = true;
    const std::string zipName = valid_utf8(zipMember);   // for showing
    loading_file_name_ = zipMember.empty() ? file_name_of(path) : file_name_of(zipName) + " (in " + file_name_of(path) + ")";
    if (!shownName.empty()) loading_file_name_ = shownName + " (in " + (zipMember.empty() ? file_name_of(path) : file_name_of(zipName) + " in " + file_name_of(path)) + ")";   //
    load_started_ticks_ = env_.services->clock().now_ticks();
    load_pause_started_ticks_ = 0;
    load_paused_ticks_ = 0;
    last_telemetry_second_ = -1;
    last_telemetry_text_.clear();
    last_load_status_.clear();
    last_tooltip_stage_.clear();
    load_overall_permille_ = load_stage_permille_ = 0;
    load_status_text_ = std::string("Starting\xE2\x80\xA6\r\n0.0% overall");
    decision_shown_ = false;
    load_job_ = job;
    update_loading_file_telemetry(true);
    std::shared_ptr<platform::EngineServices> services = env_.services;   // also starts the loader's track-parsing helpers
    load_failed_ = false;
    job->thread = env_.services->start_thread([body, files, filesOwner, pointerSize, warningBytes, wake, forcePreflight, forceWarning,
                                                  services]() {
        (void)filesOwner;
        // this thread's own allocations. Nobody else catches what leaves it, and the program would end. The
        // text gets its room first; if even that fails, the result alone says that the load failed.
        const auto outOfMemory = [&body]() {
            body->song.reset();
            body->result = LoadFlowResult::Failed;
            try {
                body->error.type = "OutOfMemoryException";
                body->error.message = messages::out_of_memory();
            }
            catch (const std::bad_alloc&) {}
        };
        try {
        body->error.type.reserve(32);
        body->error.message.reserve(128);
        std::string openError;
        std::unique_ptr<platform::ByteSource> source = files->open_read(body->path, openError);
        bool zipCancelled = false;
        if (source && zip::looks_like_zip(*source)) {   // a ZIP file (by its first bytes, whatever its name): open the MIDI file inside
            zip::OpenOptions zipOptions;
            zipOptions.monitor = body.get();
            zipOptions.member = body->zip_member;   // empty: the largest
            zipOptions.member_index = body->zip_member_index;
            body->zip_member_index = -1;
            zip::OpenResult unpacked = zip::open_midi_member(std::move(source), files, zipOptions);
            source = std::move(unpacked.source);
            body->zip_members = std::move(unpacked.midi_members);
            body->zip_member_index = unpacked.member_index;
            zipCancelled = unpacked.cancelled;
            openError = valid_utf8(unpacked.error);   // it can name a file of the ZIP file
            if (!source) {
                body->result = LoadFlowResult::Failed;
                body->error.type = zipCancelled ? kCancellationType : zip::kZipErrorType;
                body->error.message = zipCancelled ? kCancellationMessage : openError;
                body->done.store(true);
                if (wake) wake();
                return;
            }
        }
        if (!source) {
            body->result = LoadFlowResult::Failed;
            body->error.type = "IOException";
            body->error.message = openError;
        }
        else {
            body->song = std::make_shared<Song>();
            LoadFlowOptions options;
            options.monitor = body.get();
            options.force_preflight = forcePreflight;
            options.force_warning = forceWarning;
            options.warning_threshold = warningBytes;
            options.sequence = body->sequence;
            options.collect_tempo_map = true;   // the tempo-scale readout shows the file's tempo at the position
            options.threads = services.get();   // parse and merge tracks in parallel (one helper per usable processor, at most 8)
            options.decision = [body, wake](const PreflightCounts& counts, const MemoryProjection& projection) {
                return body->ask(counts, projection, wake);
            };
            // a 32-bit player loads the song's first part when memory runs out.
            options.partial_load = sizeof(void*) == 4;
            if (options.partial_load) options.free_memory = output::free_memory_for_loading;
            body->result = load_with_preflight(*source, pointerSize, options, *body->song, body->error);
        }
        }
        catch (const std::bad_alloc&) { outOfMemory(); }
        body->done.store(true);
        if (wake) wake();
    }, platform::ThreadPriority::Normal, "MIDI file loader", threadError);
    if (!job->thread) {
        loading_ = false;
        load_job_.reset();
        load_cleared_presentation();
        load_failed_ = true;
        message(UiMessage::Error, "Unable to load MIDI file", threadError.message.empty()
            ? std::string("The loading thread could not be started.") : threadError.message);
    }
    refresh();
}

void PlayerController::cancel_load()
{
    if (!load_job_) return;
    std::shared_ptr<LoadJob> job = load_job_;
    load_job_.reset();
    ++load_generation_;
    {
        std::lock_guard<std::mutex> lock(job->mutex);
        job->cancelled.store(true);
    }
    if (job->answer_event) job->answer_event->set(); else job->condition.notify_all();
    if (job->thread) job->thread->detach();
    loading_ = false;
    no_song_reason_ = 1;
    reset_loading_telemetry_state();
    load_cleared_presentation();
    decision_shown_ = false;
    refresh();
}

void PlayerController::unload_current_song()
{
    play_after_stop_pending_ = false;   // a Play waiting for the last reset was for the song that goes now
    engine_.unload();
    engine_song_.reset();
    playback_song_.reset();
    song_.reset();
    track_route_.reset();
    last_started_song_.reset();   // these three kept the old song (a giant one) in memory while the next file loaded
    scaled_song_.reset();
    scaled_source_.reset();
    track_routing_settings_ = routing::TrackRoutingSettings();
    ++song_revision_;
    file_path_.clear();
    zip_songs_.clear();   //
    zip_song_index_ = -1;
    zip_song_name_.clear();
    listed_songs_.clear();   //
    listed_song_index_ = -1;
    sequence_names_.clear();
    selected_position_us_ = 0;
    reset_live_measurements();
}

void PlayerController::finish_load(std::shared_ptr<LoadJob> job)
{
    if (job->thread) job->thread->join();
    load_job_.reset();
    loading_ = false;
    reset_loading_telemetry_state();
    load_cleared_presentation();
    decision_shown_ = false;
    if (job->result == LoadFlowResult::Declined || (job->result == LoadFlowResult::Failed && is_cancellation(job->error))) {
        // "MIDI loading cancelled. No MIDI file is loaded."
        no_song_reason_ = 1;
    }
    else if (job->result == LoadFlowResult::Failed) {
        no_song_reason_ = 2;
        load_failed_ = true;
        message_explained(UiMessage::Error, "Unable to load MIDI file", explain_load_error(job->error.type, job->error.message));
    }
    else {
        no_song_reason_ = 0;
        song_ = job->song;
        file_path_ = job->path;
        if (job->zip_member_index >= 0 && static_cast<size_t>(job->zip_member_index) < job->zip_members.size()) {   //
            zip_song_name_ = job->zip_members[static_cast<size_t>(job->zip_member_index)].name;
            if (job->zip_members.size() > 1) {
                zip_songs_ = job->zip_members;
                zip_song_index_ = job->zip_member_index;
            }
        }
        list_songs();
        selected_position_us_ = 0;
        playback_song_ = engine::make_playback_song(*song_, file_path_, song_);
        ++song_revision_;
        if (song_->running_status_repairs > 0) {
            message(UiMessage::Information, "MIDI compatibility repair",
                "This file was loaded with " + format::format_n0(song_->running_status_repairs, env_.culture) +
                (song_->running_status_repairs == 1 ? " repair" : " repairs") +
                ". The file leaves out a byte after a text or tempo entry, which the MIDI rules do not allow. Only places with one clear meaning were repaired.");
        }
        if (song_->partial)   //
            message(UiMessage::Warning, messages::partial_load_title(),
                messages::partial_load(song_->duration_us, song_->full_duration_us, env_.x64_alternative));
    }
    refresh();
}

void PlayerController::pump()
{
    if (ended_flag_.exchange(0) != 0) refresh();
    {   // (REVIEW3 low): a background final reset failed after the stop stopped waiting for it
        std::string lateFailure;
        if (engine_.take_late_final_reset_failure(lateFailure))
            message(UiMessage::Warning, "MIDI output reset failed", "The MIDI output did not accept its reset after playback stopped, so notes may still sound."
                + (lateFailure.empty() ? std::string() : "\n\nDetails: " + lateFailure));
    }
    if (probe_ && probe_->changed.exchange(0) != 0) refresh();   // R1: a Direct mode check has answered
    std::vector<engine::EngineError> failures;
    {
        std::lock_guard<std::mutex> lock(event_mutex_);
        failures.swap(failures_);
    }
    bool carriedOn = false;   // the first failure of this batch was an unplugged device and playback went on on None
    for (size_t i = 0; i < failures.size(); ++i) {
        if (carriedOn) continue;   // the later failures of the same run say the same thing
        if (continue_on_none_after_unplug()) { carriedOn = true; continue; }
        message_explained(UiMessage::Error, "Playback error", explain_engine_error(failures[i], plain_sentence_for("Playback error")));
        refresh();
    }
    if (load_job_ && load_job_->done.load()) finish_load(load_job_);
    if (open_job_ && open_job_->done.load()) output_open_finished();   
    // a Play pressed while the last Stop's reset still ran starts once it is over; a reset that does not end
    // within EngineCore::kFinalResetHungMilliseconds is reported once (the synth stopped answering).
    const int64_t resetMs = engine_.final_reset_running_milliseconds();
    if (resetMs >= engine::EngineCore::kFinalResetHungMilliseconds) {
        if (!final_reset_hung_reported_) {
            final_reset_hung_reported_ = true;
            play_after_stop_pending_ = false;
            message(UiMessage::Error, "Unable to stop MIDI output safely",
                "The MIDI output did not finish its reset within " + std::to_string(engine::EngineCore::kFinalResetHungMilliseconds / 1000) +
                " seconds after playback stopped. The synthesizer may have stopped answering. Play stays unavailable until it answers; "
                "if it never does, close this program and start it again.");
            refresh();
        }
    }
    else if (resetMs == 0) final_reset_hung_reported_ = false;
    close_deferred_outputs();   //
    if (play_after_stop_pending_ && !open_job_ && !engine_.has_live_worker() && engine_.state() != PlaybackState::Playing &&
        engine_.state() != PlaybackState::Paused) {
        play_after_stop_pending_ = false;
        play_clicked();
    }
}

bool PlayerController::large_file_decision_pending(std::string& title, std::string& heading, std::string& text)
{
    if (!load_job_ || decision_shown_) return false;
    std::shared_ptr<LoadJob> job = load_job_;
    std::lock_guard<std::mutex> lock(job->mutex);
    if (!job->decision_pending || job->decision_answered) return false;
    decision_shown_ = true;
    begin_loading_decision_pause();
    title = "Large MIDI memory warning";
    heading = "This MIDI may need a large amount of memory.";
    MemoryProjection shown = job->projection;
    if (env_.architecture_limit_bytes > 0 && shown.pointer_size == 4)   // judge the 32-bit risk against the address space, not a RAM-based threshold
        shown.architecture_risk = shown.peak_high >= env_.architecture_limit_bytes || shown.routing_peak_total >= env_.architecture_limit_bytes;
    shown.x64_alternative = env_.x64_alternative;
    text = format::create_large_midi_message(file_name_of(job->path), job->counts.dispatchable_events,
        shown, env_.culture);
    return true;
}

void PlayerController::answer_large_file(bool accepted)
{
    if (!load_job_) { decision_shown_ = false; return; }
    std::shared_ptr<LoadJob> job = load_job_;
    {
        std::lock_guard<std::mutex> lock(job->mutex);
        job->decision_accepted = accepted;
        job->decision_answered = true;
    }
    if (job->answer_event) job->answer_event->set(); else job->condition.notify_all();
    decision_shown_ = false;
    end_loading_decision_pause();
}

void PlayerController::begin_loading_decision_pause()
{
    if (load_started_ticks_ == 0 || load_pause_started_ticks_ != 0) return;
    load_pause_started_ticks_ = env_.services->clock().now_ticks();
    update_loading_file_telemetry(true);
}

void PlayerController::end_loading_decision_pause()
{
    if (load_pause_started_ticks_ == 0) return;
    int64_t now = env_.services->clock().now_ticks();
    if (load_started_ticks_ != 0) load_paused_ticks_ += std::max<int64_t>(0, now - load_pause_started_ticks_);
    load_pause_started_ticks_ = 0;
    update_loading_file_telemetry(true);
}

void PlayerController::reset_loading_telemetry_state()
{
    load_started_ticks_ = 0;
    load_pause_started_ticks_ = 0;
    load_paused_ticks_ = 0;
    last_telemetry_second_ = -1;
    last_telemetry_text_.clear();
}

void PlayerController::update_loading_file_telemetry(bool force)
{
    if (!loading_ || loading_file_name_.empty()) return;
    int64_t now = env_.services->clock().now_ticks();
    int64_t elapsed = format::compute_loading_elapsed_seconds(load_started_ticks_, load_pause_started_ticks_,
        load_paused_ticks_, now, env_.services->clock().frequency());
    if (!force && elapsed == last_telemetry_second_) return;
    int64_t privateBytes = env_.private_bytes ? env_.private_bytes() : 0;
    std::string telemetry = format::format_loading_telemetry(elapsed, privateBytes, compact_, env_.culture);
    if (telemetry != last_telemetry_text_) {
        last_telemetry_text_ = telemetry;
        loading_file_text_ = "Loading " + loading_file_name_ + "\xE2\x80\xA6\r\n" + telemetry;
    }
    last_telemetry_second_ = elapsed;
}

void PlayerController::update_load_status()
{
    if (!loading_ || !load_job_) return;
    LoadProgress progress;
    {
        std::lock_guard<std::mutex> lock(load_job_->mutex);
        if (!load_job_->have_progress) return;
        progress = load_job_->latest;
    }
    load_overall_permille_ = progress.overall_permille();
    load_stage_permille_ = progress.stage_permille();
    update_loading_file_telemetry(false);
    load_status_text_ = format::format_load_status(progress.stage, load_overall_permille_, load_stage_permille_, env_.culture);
    if (last_tooltip_stage_ != progress.stage) {
        last_tooltip_stage_ = progress.stage;
        load_tooltip_text_ = progress.stage + "\r\n" +
            "The upper bar shows all of the loading, the lower bar the current step. Click Cancel to stop loading.";
    }
}

// ------------------------------------------------------------------ Track routing and the windows' hooks

routing::RoutingSong PlayerController::routing_song() const
{
    routing::RoutingSong source;
    if (!song_) return source;
    source.events = models::EventSource(&song_->store);
    source.track_count = song_->track_count;
    source.duration_us = song_->duration_us;
    source.tracks = &song_->tracks;
    source.identity = &song_->store;
    return source;
}

bool PlayerController::track_routing_available() { return song_ != nullptr && !loading_ && !engine_active() && !output_changing(); }

bool PlayerController::apply_track_route(std::shared_ptr<const routing::CompiledTrackRoute> route, bool explicitlyConfirmed,
    const routing::TrackRoutingSettings* settings, std::string& error)
{
    error.clear();
    if (engine_active() || output_changing()) { error = "Track routing can be changed only while playback is stopped."; return false; }
    if (!song_) { error = "Open a MIDI file before you apply a track routing."; return false; }
    if (route && route->requires_explicit_apply && !explicitlyConfirmed) {
        error = "This routing changes instruments or lets parts disturb each other, so it must be confirmed first.";
        return false;
    }
    // Construct the immutable derived view first so a bad plan cannot disturb the current song.
    std::shared_ptr<routing::TrackRoutedEventStore> view;
    std::shared_ptr<engine::PlaybackSong> routed;
    if (route) {
        try {
            view = std::make_shared<routing::TrackRoutedEventStore>(routing_song(), route);
            struct Keep {
                std::shared_ptr<Song> song;
                std::shared_ptr<const routing::CompiledTrackRoute> route;
                std::shared_ptr<routing::TrackRoutedEventStore> view;
            };
            std::shared_ptr<Keep> keep = std::make_shared<Keep>();
            keep->song = song_;
            keep->route = route;
            keep->view = view;
            routed = engine::make_playback_song(*song_, *view, file_path_, keep);
        }
        catch (const models::ModelException& exception) {
            error = exception.message;
            return false;
        }
        catch (const std::bad_alloc&) {   // nobody above catches it, so the program ended (big songs, 32-bit)
            error = "There is not enough memory to apply the track routing.";
            return false;
        }
    }
    engine_.unload();
    engine_song_.reset();
    track_route_ = route;
    track_routing_settings_ = route && settings ? *settings : routing::TrackRoutingSettings();
    // a Play still waiting for its output starts the song as it is now, with this route; without this the opened
    // output found another song than the one Play was pressed for and called that Play off without a word.
    const bool playWaits = open_job_ && open_song_ == playback_song_;
    playback_song_ = route ? routed : engine::make_playback_song(*song_, file_path_, song_);
    if (playWaits) open_song_ = playback_song_;
    reset_live_measurements();
    ++song_revision_;
    refresh();
    return true;
}

analysis::AnalysisConfiguration PlayerController::analysis_configuration()
{
    analysis::AnalysisConfiguration c;
    c.simulate_slowdown = engine_.simulate_slowdown();
    c.service_duration_mode = engine_.service_duration_mode();
    c.processing_us = engine_.processing_microseconds();
    c.midi_bitrate = engine_.midi_bitrate();
    c.events_per_second = engine_.events_per_second();
    bool intervalGate = per_note_gate_ || delayed_note_off_;
    c.queue_length_limit_enabled = !intervalGate && remembered_ordinary_queue_limit_enabled_;
    c.queue_length_limit = remembered_event_count_limit_;
    c.queue_age_limit_enabled = queue_age_limit_enabled_;
    c.queue_age_limit_us = remembered_queue_age_limit_;
    c.overflow_policy = selected_overflow_policy();
    c.per_note_interval_gate_enabled = per_note_gate_;
    c.delayed_note_off_enabled = delayed_note_off_;
    c.scale_note_interval_by_traffic = scale_note_interval_;
    c.output_paced_timeline = output_paced_;
    c.output_paced_allowance_us = output_paced_allowance_us_;
    c.interval_polyphony_limit_enabled = interval_polyphony_limit_enabled_;
    c.interval_polyphony_limit = remembered_interval_polyphony_limit_;
    c.note_attack_limit_enabled = note_attack_limit_;
    c.output_rate_limit_enabled = output_rate_limit_;
    c.apply_queue_limit_without_slowdown = apply_queue_limit_without_slowdown_;
    // set only where it changes the result, so that switching it leaves every other analysis current.
    c.preserve_playback_queue = preserve_queue_ && c.simulate_slowdown && c.queue_length_limit_enabled && !note_attack_limit_ && !output_rate_limit_;
    return c;
}

std::shared_ptr<const overrides::AnalysisOverrideSnapshot> PlayerController::capture_override_snapshot()
{
    std::vector<int32_t> values(16 * overrides::kAttributeCount);
    for (int channel = 0; channel < 16; ++channel)
        for (int attribute = 0; attribute < overrides::kAttributeCount; ++attribute)
            values[static_cast<size_t>(channel * overrides::kAttributeCount + attribute)] =
                engine_.channel_override(channel, static_cast<ChannelAttribute>(attribute));
    return std::make_shared<overrides::AnalysisOverrideSnapshot>(values);
}

int64_t PlayerController::playback_position_for_readouts()
{
    PlaybackSnapshot snapshot = engine_.snapshot();
    return snapshot.state == PlaybackState::Stopped ? selected_position_us_ : snapshot.intended_timeline_microseconds;
}

// ------------------------------------------------------------------ shutdown

bool PlayerController::shutdown()
{
    cancel_load();
    // closing while a song plays (or is paused): stop it first, as the Stop button does, so the worker's final
    // reset (SnappySynth: 3-4 s) finishes in the background and is waited for just below. dispose()'s own stop gives that
    // reset only kFinalResetGraceMilliseconds and then reported "MIDI output is still stopping", and the window stayed open.
    // A send that never returns is reported by dispose() below, as before.
    // Only while playing or paused: after a Stop (state Stopped, its reset still running) nothing more is stopped here.
    if (engine_.state() != PlaybackState::Stopped) (void)engine_.stop();
    // after Stop the worker thread runs its own final reset (engine_worker: SnappySynth 3-4 s) and is alive until
    // it ends; dispose() would call it a worker that did not stop and the window would stay open for good. Wait for that reset
    // first, with the same limit as the closes below; a reset that never ends leaves dispose() to report it as before.
    engine_.run_after_final_resets(engine::EngineCore::kFinalResetHungMilliseconds, std::function<void()>());
    engine::EngineError error = engine_.dispose();
    if (!error.ok() && engine_.has_live_worker()) {   // only a send still inside the driver keeps the window open
        message_explained(UiMessage::Warning, "MIDI output is still stopping", explain_engine_error(error, "The MIDI output is still stopping."));
        return false;
    }
    if (live_) live_->stop();   // MIDI In's inputs and engine end before the outputs it sends to are closed
    // an output still opening is left to its thread, which holds it; it closes when that thread lets go of it
    // (its destructor) or with the process. Closing it now would run inside its open.
    std::shared_ptr<OpenJob> opening = open_job_;
    abandon_output_open();
    // a final reset may still run in the background (Stop, then the window closed at once); a close, or the
    // output's destructor, unloads a KDMAPI provider's DLL, so the closes wait for that reset (SnappySynth: 3-4 s). If it
    // never ends, the outputs are left open and alive for the process's exit instead of unloading the DLL under it.
    std::vector<std::shared_ptr<platform::MidiOutput> > closes;
    closes.swap(deferred_closes_);
    if (!opening || !opening->uses(winmm_)) closes.push_back(winmm_);
    if (!opening || !opening->uses(direct_)) closes.push_back(direct_);
    if (!opening || !opening->uses(kdmapi_)) closes.push_back(kdmapi_);
    closes.push_back(null_);
    const bool closed = engine_.run_after_final_resets(engine::EngineCore::kFinalResetHungMilliseconds, [&closes] {
        std::vector<platform::MidiOutput*> done;
        for (size_t i = 0; i < closes.size(); ++i) {
            if (!closes[i] || std::find(done.begin(), done.end(), closes[i].get()) != done.end()) continue;
            done.push_back(closes[i].get());
            closes[i]->close();
        }
    });
    if (!closed) new std::vector<std::shared_ptr<platform::MidiOutput> >(closes);   // deliberately kept to the process's end
    return true;
}

bool PlayerController::begin_shutdown(std::function<void()> done)
{
    if (shutdown_thread_) return true;   // a second close while the first waits: nothing more
    if (!env_.services) return false;
    shutdown_result_.store(false);
    platform::PlatformError threadError;
    shutdown_thread_ = env_.services->start_thread([this, done]() {
        shutdown_result_.store(shutdown());
        if (done) done();
    }, platform::ThreadPriority::Normal, "Player close", threadError);
    return static_cast<bool>(shutdown_thread_);
}

bool PlayerController::finish_shutdown()
{
    if (!shutdown_thread_) return shutdown_result_.load();
    shutdown_thread_->join();
    shutdown_thread_.reset();
    return shutdown_result_.load();
}

void PlayerController::abandon_output_open()
{
    if (!open_job_) return;
    std::shared_ptr<OpenJob> job = open_job_;
    open_job_.reset();
    open_song_.reset();
    if (job->thread) job->thread->detach();
}

// ------------------------------------------------------------------ view

const PlayerView& PlayerController::view()
{
    PlayerView& v = view_;
    PlaybackState state = engine_.state();
    bool active = state == PlaybackState::Playing || state == PlaybackState::Paused;
    bool intervalGate = per_note_gate_ || delayed_note_off_;
    bool gate = intervalGate || note_attack_limit_ || output_rate_limit_;
    bool slowdown = engine_.simulate_slowdown();
    bool limited = queue_check_;
    ServiceDurationMode mode = engine_.service_duration_mode();
    bool forwardModel = !gate && limited && !slowdown && apply_queue_limit_without_slowdown_ &&
        is_ordinary_rate_choice(selected_rate_choice_);

    // file and output
    v.loading = loading_;
    v.open_button_text = loading_ ? "Cancel" : "Open MIDI...";
    if (loading_) {
        v.file_text = loading_file_text_;
        v.file_tooltip = file_path_.empty() ? std::string() : file_path_;
        if (load_job_)
            v.file_tooltip = load_job_->path + "\r\n" +
                "The second line shows how long loading has taken and how much memory the player has reserved for itself, in memory or on the disk.";
#ifdef MIDIBN_WIN98_BUILD
        if (load_job_) v.file_tooltip = load_job_->path + "\r\n" + "The second line shows the elapsed loading time.";   // Windows 98: no memory reading (the project decisions Q5)
#endif
        v.file_info.clear();
        v.file_info_tooltip.clear();
    }
    else if (song_) {
        v.file_text = file_name_of(file_path_);
        v.file_tooltip = file_path_;
        if (!zip_song_name_.empty()) {   // the MIDI file's name with the ZIP file's name
            v.file_text = file_name_of(valid_utf8(zip_song_name_)) + " (in " + v.file_text + ")";
            v.file_tooltip += "\r\n" + valid_utf8(zip_song_name_);
            if (zip_songs_.size() > 1)
                v.file_tooltip += " (song " + std::to_string(zip_song_index_ + 1) + " of " + std::to_string(zip_songs_.size()) +
                    " in this zip)";
        }
        if (!sequence_names_.empty() && song_->sequence_index >= 0) {   // the song's name with the file's name
            const std::string& name = sequence_names_[static_cast<size_t>(song_->sequence_index)];
            v.file_text = name + " (in " + (zip_song_name_.empty() ? v.file_text : file_name_of(valid_utf8(zip_song_name_)) + " in " + file_name_of(file_path_)) + ")";
            v.file_tooltip += "\r\n" + name + " (song " + std::to_string(song_->sequence_index + 1) + " of " +
                std::to_string(sequence_names_.size()) + " in this file)";
        }
        format::FileSummary summary;
        summary.event_count = song_->store.count();
        summary.track_count = song_->track_count;
        summary.note_count = song_->note_count;
        summary.duration_us = song_->duration_us;
        summary.running_status_repairs = song_->running_status_repairs;
        summary.repairs = song_->repairs;
        v.file_info = format::format_file_information(summary, compact_, env_.culture);
        v.file_info_tooltip = format::format_file_information(summary, false, env_.culture);
        if (summary.event_count == 0)   // nothing to play; no zero figures, so the reason fits on screen
            v.file_info = v.file_info_tooltip = format::format_nothing_to_play_information(summary, env_.culture);
    }
    else {
        v.file_text = "No file loaded";
        v.file_tooltip.clear();
        v.file_info = settings_note_;   // empty unless the settings file needs a word (shown until a file is loaded)
        v.file_info_tooltip.clear();
    }
    if (!settings_note_.empty())
        v.file_info_tooltip += (v.file_info_tooltip.empty() ? std::string() : std::string("\r\n\r\n")) + settings_note_ +
            (settings_note_detail_.empty() ? std::string() : "\r\n\r\nDetails: " + settings_note_detail_);
    v.notice = notice_;
    v.notice_tooltip = notice_.empty() || notice_detail_.empty() ? notice_ : notice_ + "\r\n\r\n" + notice_detail_;
    v.load_overall_permille = load_overall_permille_;
    v.load_stage_permille = load_stage_permille_;
    v.load_status = load_status_text_;
    v.load_tooltip = load_tooltip_text_;
    v.state_text = engine::playback_state_name(state);
    if (open_job_) v.state_text = "Opening " + opening_output_name() + "\xE2\x80\xA6";   //
    v.kdmapi_checked = kdmapi_checked_;
    v.direct_checked = direct_checked_;
    direct_status(v.direct_enabled, v.direct_tooltip);
    v.output_items = output_items_;
    v.output_selected = output_index_;
    if (!awaited_device_.empty() && output_index_ == 0) {
        v.output_items.push_back(awaited_device_ + " (unplugged)");
        v.output_selected = static_cast<int>(v.output_items.size()) - 1;
        if (state == PlaybackState::Playing || state == PlaybackState::Paused)
            v.state_text = std::string(engine::playback_state_name(state)) + " - " + awaited_device_ + " unplugged; no sound until it is plugged in again";
    }
    v.output_enabled = !kdmapi_checked_ && !output_items_.empty();

    // queue
    v.queue_check_checked = queue_check_;
    v.queue_check_enabled = intervalGate ? true : !gate;   // also while playing (restarts at the same place)
    v.queue_check_text = intervalGate ? (compact_ ? "Interval limit:" : "Interval polyphony limit:")
        : queue_age_limit_enabled_ ? (compact_ ? "Wait limit:" : "Queue waiting-time limit:")
        : (compact_ ? "Queue limit:" : "Queue length limit:");
    v.queue_check_tooltip = queue_check_tooltip_;
    v.queue_value.value = queue_drag_pending_ ? queue_drag_value_ : queue_value_.value;   // a drag value shows at once
    v.queue_value.minimum = queue_value_.minimum;
    v.queue_value.maximum = queue_value_.maximum;
    v.queue_value.increment = queue_value_.increment;
    // also while playing or paused; the interval limit and the forward-only length restart playback
    // at the same place (set_queue_value)
    v.queue_value.enabled = intervalGate ? limited : (!gate && limited);
    v.queue_value.visible = true;
    v.queue_value.coarse_units = 1;
    v.queue_value.coarse_pixels = 4;
    v.queue_value.fine_units = 1;
    v.queue_value.fine_pixels = 2;
    v.queue_value.scrub = intervalGate ? ScrubKind::None : queue_age_limit_enabled_ ? ScrubKind::QueueAge : ScrubKind::Queue;
    v.queue_value.name = queue_value_name_;
    v.queue_value.tooltip = queue_value_tooltip_;
    // the list of common values follows what the box means now
    v.queue_value.common_box = static_cast<int>(intervalGate ? CommonBox::QueuePolyphony : queue_age_limit_enabled_ ? CommonBox::QueueWaitUs : CommonBox::QueueLength);
    v.queue_value.common_default = intervalGate ? engine::EngineCore::kDefaultIntervalPolyphonyLimit : queue_age_limit_enabled_ ? engine::EngineCore::kDefaultQueueAgeLimitMicroseconds : engine::EngineCore::kDefaultQueueLengthLimit;
    v.events_label = events_label_;
    v.overflow_items.clear();
    for (size_t i = 0; i < overflow_items_.size(); ++i) v.overflow_items.push_back(overflow_items_[i].text);
    v.overflow_selected = overflow_selected_;
    v.overflow_enabled = !intervalGate && !gate && limited;   // also while playing (see set_overflow_selection)
    v.overflow_tooltip = overflow_tooltip_;
    {
        // these choices are refused only with "Apply queue limit without slowdown" and no simulated
        // slowdown; say so only then, in the engine's own words.
        if (is_unsupported_forward_queue_selection())
            v.overflow_tooltip += "\r\nWith Apply queue limit without slowdown this choice cannot work, because it would take back MIDI already sent. Untick that option in the menu, or choose Drop incoming complete notes or Drop newest events.";
        // The queue tick says why it is greyed only while it is greyed.
        if (!v.queue_check_enabled) {
            // never greyed for playing any more (a change restarts playback at the same place)
            if (gate && !intervalGate) v.queue_check_tooltip += "\r\nIt does not apply while Note attack limit or Output rate limit is chosen.";
        }
    }

    // rate model
    v.rate_label = compact_ ? "Rate:" : "Rate model:";
    v.rate_choice = selected_rate_choice_;
    v.rate_forward_heading = is_ordinary_rate_choice(selected_rate_choice_) && queue_check_ && apply_queue_limit_without_slowdown_;
    v.rate_tooltip =
        "Chooses how the player simulates a slower synthesizer.\r\nNone slows nothing down. With a time per event, a bitrate or an event rate, events wait until the simulated synthesizer is free; with \"Apply queue limit without slowdown\" they do not wait, and those too many are dropped. The gates limit how often notes may start or change, or how much is sent. The group headings in the list cannot be chosen.";
    bool none = selected_rate_choice_ == RateModelChoice::None;
    if (none) v.service_value_label.clear();
    else if (mode == ServiceDurationMode::MidiBitrate) v.service_value_label = compact_ ? "Bitrate:" : "MIDI bitrate:";
    else if (mode == ServiceDurationMode::EventsPerSecond)
        v.service_value_label = note_attack_limit_ ? "Note starts/sec:"
            : output_rate_limit_ ? (compact_ ? "Max output rate:" : "Maximum output rate:") : "Events/sec:";
    else
        v.service_value_label = delayed_note_off_ ? (compact_ ? "Min NoteOn:" : "Minimum NoteOn duration:")
            : (compact_ ? "Time/event:" : "Processing time per event:");
    v.processing_value.value = processing_value_.value;
    v.processing_value.minimum = processing_value_.minimum;
    v.processing_value.maximum = processing_value_.maximum;
    v.processing_value.increment = processing_value_.increment;
    v.processing_value.visible = !none;
    v.processing_value.enabled = gate || slowdown || forwardModel;
    // the Processing time per event box shows milliseconds with three decimals; the value stays microseconds.
    const bool millisecondsBox = mode == ServiceDurationMode::ProcessingTime && !delayed_note_off_;
    v.processing_value.decimals = millisecondsBox ? 3 : 0;
    v.processing_value.coarse_units = 16;
    v.processing_value.coarse_pixels = 1;
    v.processing_value.fine_units = 1;
    v.processing_value.fine_pixels = 1;
    v.processing_value.scrub = ScrubKind::Rate;
    v.processing_value.name = processing_name_;
    v.processing_value.tooltip = processing_tooltip_;
    v.processing_value.common_box = static_cast<int>(mode == ServiceDurationMode::MidiBitrate ? CommonBox::ProcessingBitrate : mode == ServiceDurationMode::EventsPerSecond ? CommonBox::ProcessingEventsPerSecond : millisecondsBox ? CommonBox::ProcessingMilliseconds : CommonBox::ProcessingMicroseconds);
    // The per-second meanings have defaults too: Note starts/sec 100, Events/sec and Maximum output rate 10,000
    // (the start values of remembered_attack_rate_ / remembered_ordinary_event_rate_ / remembered_output_rate_). The shared list
    // builder adds 100, which the base list does not have, and marks either one "(default)".
    v.processing_value.common_default = mode == ServiceDurationMode::MidiBitrate ? models::kFivePinDinBitrate
        : mode == ServiceDurationMode::EventsPerSecond ? (note_attack_limit_ ? 100 : 10000) : 100;
    v.service_unit = mode == ServiceDurationMode::MidiBitrate ? "bit/s"
        : mode == ServiceDurationMode::EventsPerSecond ? "" : delayed_note_off_ ? "\xC2\xB5s" : "ms";
    v.service_unit_visible = !none;
    v.din_visible = !none && !compact_ && mode == ServiceDurationMode::MidiBitrate;
    v.din_enabled = !gate && (slowdown || forwardModel) && mode == ServiceDurationMode::MidiBitrate;
    v.slider_value = none ? 0 : slider_value_;
    v.slider_enabled = gate || slowdown || forwardModel;
    v.slider_tooltip = slider_tooltip_;

    // tempo scale
    v.tempo_value.value = tempo_box_;
    v.tempo_value.minimum = 10;
    v.tempo_value.maximum = 400;
    v.tempo_value.increment = 1;
    v.tempo_value.enabled = true;
    v.tempo_value.visible = true;
    v.tempo_value.coarse_units = 1;
    v.tempo_value.coarse_pixels = 4;   // (project decision of 12-16): was 2 (1 % per 2 pixels), now 1 % per 4 pixels
    v.tempo_value.fine_units = 1;
    v.tempo_value.fine_pixels = 16;    // Shift: was 1 % per 8 pixels, now per 16
    v.tempo_value.scrub = ScrubKind::None;
    v.tempo_value.name = "Tempo scale in percent";
    v.tempo_value.common_box = static_cast<int>(CommonBox::TempoPercent);
    v.tempo_value.common_default = 100;
    v.tempo_value.tooltip = "Tempo scale: how fast the song plays, from 10 % to 400 %. 100 % plays the song as written. "
        "At 200 % the song plays twice as fast, and the notes arrive twice as often, so a busy song needs twice the rate. "
        "Drag the number or type a value; a change while playing carries on from the current spot. "
        "It starts at 100 % each time the player starts.";
    {
        std::string percent = format::format_trimmed(static_cast<double>(tempo_box_), 0, env_.culture) + " %";
        if (!song_ || song_->tempo_map.empty()) {
            // The file has no tempo change (or none is loaded): the default 120 BPM.
            double fileBpm = 120.0;
            v.tempo_readout = format_bpm(fileBpm, env_.culture) + " BPM" +
                (tempo_box_ == 100 ? std::string(" (") + percent + ")"
                                       : " -> " + format_bpm(fileBpm * tempo_box_ / 100.0, env_.culture) + " BPM (" + percent + ")");
        } else {
            double fileBpm = 60000000.0 / file_tempo_at(*song_, selected_position_us_);
            v.tempo_readout = format_bpm(fileBpm, env_.culture) + " BPM" +
                (tempo_box_ == 100 ? std::string(" (") + percent + ")"
                                       : " -> " + format_bpm(fileBpm * tempo_box_ / 100.0, env_.culture) + " BPM (" + percent + ")");
        }
    }

    // playback
    bool unsupported = is_unsupported_forward_queue_selection();
    v.play_text = state == PlaybackState::Playing ? "Pause" : state == PlaybackState::Paused ? "Resume" : "Play";
    const bool nothingToPlay = song_ != nullptr && song_->store.count() == 0;   //
    v.play_enabled = song_ != nullptr && !loading_ && !open_job_ && (active || (!unsupported && !nothingToPlay));
    v.play_tooltip = unsupported
        ? "This Overflow choice does not work with \"Apply queue limit without slowdown\", because it would take back MIDI already sent. Choose another one, or untick that option in the menu."
        : nothingToPlay && !active ? "Nothing to play: this file has no notes or other events." : "";
    v.stop_enabled = active || state == PlaybackState::Completed || (open_job_ && open_purpose_ != OpenPurpose::LiveFollow && !open_cancelled_);
    v.seek_enabled = song_ != nullptr && !loading_;
    v.position_us = selected_position_us_;
    v.duration_us = song_ ? song_->duration_us : 0;
    v.statistics = statistics_;
    update_live_input_view();

    // menu
    v.menu.apply_queue_limit_checked = apply_queue_limit_without_slowdown_;
    // usable during playback too (live, or a restart at the same place; see apply_menu_toggle)
    v.menu.apply_queue_limit_enabled = !intervalGate;
    v.menu.queue_age_checked = queue_age_limit_enabled_;
    v.menu.queue_age_enabled = !intervalGate;
    v.menu.chase_checked = chase_midi_state_;
    v.menu.chase_enabled = true;
    v.menu.preserve_checked = preserve_queue_;
    v.menu.preserve_enabled = true;
    v.menu.output_paced_checked = output_paced_;
    v.menu.output_paced_enabled = true;
    v.menu.scale_interval_checked = scale_note_interval_;
    v.menu.scale_interval_enabled = true;
    v.menu.track_routing_checked = track_route_ != nullptr;
    v.menu.track_routing_enabled = song_ != nullptr && !loading_ && !active && !output_changing();
    return v;
}

// ------------------------------------------------------------------ MIDI In (DD-231)

namespace {
std::string grouped(int64_t value)
{
    std::string digits = std::to_string(value < 0 ? -value : value);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return value < 0 ? "-" + out : out;
}
} // namespace

void PlayerController::update_live_input_view()
{
    if (!live_input_on()) {
        view_.live_input_text.clear();
        view_.live_input_tooltip.clear();
        return;
    }
    const LiveInputStats s = live_->stats();
    const std::string waiting = live_->status_summary();   // the real state when a chosen device is not listening
    view_.live_input_text = "Live in: " + grouped(s.received) + " received, " + grouped(s.played) + " played, " + grouped(s.dropped) + " dropped" +
        (waiting.empty() ? std::string() : " - " + waiting);
    view_.live_input_tooltip = "MIDI In (live playing). These figures count only the live MIDI that arrives from your input devices. "
        "Keys that join the song's queue (\"Live notes skip the song's queue\" off, while a song plays) are counted here as received only; "
        "they are played or dropped in the song's own figures above. With it off, keys that sound on their own (no song playing, paused, Preserve playback queue on) are counted here and also in the song's figures above. "
        "Live MIDI that sounds on its own goes through the same processing settings as the song "
        "(rate model, queue limits, overflow), in a queue of its own.\n\nReceived: messages that arrived" +
        std::string(s.resent_state > 0 ? " (including " + grouped(s.resent_state) + " controller and instrument messages sent again to a newly chosen output)" : "") +
        ". Played: sent to the output. "
        "Dropped: not played (removed by the processing settings" + std::string(s.lost_at_input > 0 ? ", or lost at the input: " + grouped(s.lost_at_input) : "") +
        ").\nWaiting now: " + grouped(s.queue_length) + ". Current lag: " + grouped(s.current_lag_microseconds) + " us. Maximum lag: " +
        grouped(s.maximum_lag_microseconds) + " us.\nIgnored by default: " + grouped(s.ignored_timing) +
        " clock and active-sensing messages (they carry no music).";
}

std::shared_ptr<platform::MidiOutput> PlayerController::engine_output(const std::shared_ptr<platform::MidiOutput>& real)
{
    return live_input_on() ? live_->bind_output(real) : real;
}

void PlayerController::refresh_live_inputs()
{
    live_items_.clear();
    live_item_ids_.clear();
    if (!live_input_available()) return;
    for (const platform::InputDeviceInfo& info : env_.list_inputs()) {
        live_items_.push_back(info.name);
        live_item_ids_.push_back(info.device_id);
    }
}

bool PlayerController::live_input_device_ticked(size_t index) const
{
    if (index >= live_items_.size()) return false;
    return std::find(live_ticked_names_.begin(), live_ticked_names_.end(), live_items_[index]) != live_ticked_names_.end();
}

void PlayerController::toggle_live_input_device(size_t index)
{
    if (index >= live_items_.size()) return;
    std::vector<std::string>::iterator found = std::find(live_ticked_names_.begin(), live_ticked_names_.end(), live_items_[index]);
    if (found != live_ticked_names_.end()) live_ticked_names_.erase(found);
    else live_ticked_names_.push_back(live_items_[index]);
    // a change while MIDI In is on takes effect at once, without turning it off and on again.
    if (live_input_on()) live_->set_wanted_devices(live_ticked_names_);
}

std::vector<PlayerController::LiveInputListItem> PlayerController::live_input_list()
{
    refresh_live_inputs();
    std::vector<LiveInputListItem> list;
    for (const std::string& name : live_items_) {
        LiveInputListItem item;
        item.name = name;
        item.ticked = std::find(live_ticked_names_.begin(), live_ticked_names_.end(), name) != live_ticked_names_.end();
        list.push_back(item);
    }
    for (const std::string& name : live_ticked_names_)
        if (std::find(live_items_.begin(), live_items_.end(), name) == live_items_.end()) {
            LiveInputListItem item;
            item.name = name;
            item.ticked = true;
            item.connected = false;
            list.push_back(item);
        }
    return list;
}

void PlayerController::set_live_input_device(const std::string& name, bool ticked)
{
    std::vector<std::string>::iterator found = std::find(live_ticked_names_.begin(), live_ticked_names_.end(), name);
    if (ticked && found == live_ticked_names_.end()) live_ticked_names_.push_back(name);
    else if (!ticked && found != live_ticked_names_.end()) live_ticked_names_.erase(found);
    else return;
    if (live_input_on()) live_->set_wanted_devices(live_ticked_names_);
}

std::string PlayerController::live_input_status_text() const
{
    if (!live_input_on()) return "MIDI In is off. Tick \"Use MIDI In\" to play live from the chosen inputs.";
    const std::vector<LiveInputDeviceStatus> devices = live_->input_status();
    if (devices.empty())
        return "MIDI In is on and waiting for an input device to be chosen.";
    int listening = 0;
    for (const LiveInputDeviceStatus& d : devices) if (d.state == LiveInputDeviceStatus::State::Listening) ++listening;
    std::string text = listening == static_cast<int>(devices.size()) ? "MIDI In is on and listening." :
        listening > 0 ? "MIDI In is on. Listening to some of the chosen devices; the others are being waited for." :
        "MIDI In is on, but none of the chosen devices is connected right now. It starts listening by itself when one is back.";
    for (const LiveInputDeviceStatus& d : devices) text += "\r\n" + d.name + ": " + d.detail;
    return text;
}

bool PlayerController::live_input_feedback_risk(std::string& question) const
{
    ensure_devices();
    if (kdmapi_checked_) return false;   // KDMAPI has no named device
    if (output_index_ <= 0 || static_cast<size_t>(output_index_) >= output_items_.size()) return false;   // None
    const std::string& out = output_items_[static_cast<size_t>(output_index_)];
    for (const std::string& in : live_ticked_names_)
        if (in == out) {
            question = "\"" + in + "\" is both a MIDI input you chose and the MIDI output. If that device sends back what it receives, "
                "every note would go round in a circle and could sound endlessly.\n\nAre you sure you want to use it as both?";
            return true;
        }
    return false;
}

void PlayerController::set_live_skips_queue(bool skip)
{
    live_skips_queue_ = skip;
    app::set_live_skips_queue(skip);
}

void PlayerController::set_live_input_on(bool on)
{
    if (!on) {
        if (live_) live_->stop();
        refresh();
        return;
    }
    if (!live_input_available()) return;
    refresh_live_inputs();
    // no device chosen is allowed (MIDI In waits); the devices are kept by name and opened again by themselves.
    const std::vector<std::string> names = live_ticked_names_;
    const PlaybackState state = engine_.state();
    const bool songActive = state == PlaybackState::Playing || state == PlaybackState::Paused;
    if (!live_) {
        LiveInputSession::Environment env;
        env.services = env_.services;
        env.list_inputs = env_.list_inputs;
        env.create_input = env_.create_input;
        live_.reset(new LiveInputSession(env));
    }
    ensure_devices();
    std::shared_ptr<platform::MidiOutput> real = active_output_;
    if (!songActive || !real) {
        Failure failure;
        if (engine_.has_live_worker()) {
            message(UiMessage::Warning, "MIDI output is still stopping", "The MIDI output is still busy with the end of the last playback. Try again in a moment.");
            return;
        }
        // (REVIEW14 1): the last Stop's reset still runs in the background (SnappySynth: 3-4 s), or closes wait
        // for it: opening here would call into the same provider from a second thread (the m2-after-ss crash class).
        if (engine_.final_reset_running_milliseconds() != 0 || !deferred_closes_.empty()) {
            message(UiMessage::Warning, "MIDI output is still stopping", "The MIDI output is still finishing its reset after playback stopped. Try again in a moment.");
            return;
        }
        if (open_job_) {   // nothing else may touch the output while it opens
            message(UiMessage::Information, "MIDI output is still opening", "The MIDI output is still opening. Try again in a moment.");
            return;
        }
        real = open_selected_output(failure);
        if (!real) { message(UiMessage::Error, "Unable to turn on MIDI In", failure.message); return; }
        active_output_ = real;
    }
    std::string error;
    // (review finding 5): while the song still sends straight to `real`, arriving MIDI waits, so two threads never
    // send to the same output at once; it plays as soon as the song has moved onto the shared output.
    if (!live_->start(real, selected_processing_mode(), engine_, names, error, songActive)) {
        message(UiMessage::Error, "Unable to turn on MIDI In", "MIDI In could not be started.\n\nDetails: " + error);
        return;
    }
    if (songActive) {
        try_restart_for_processing_mode_change(state, nullptr);   // the song moves onto the shared output
        live_->release_input_hold();
    }
    refresh();
}

} // namespace app
} // namespace midibn

// MIDI In live playback (post-2.0, DD-231). Platform neutral.
//
// How it works: a second playback engine (the "live engine", an ordinary engine::PlaybackEngine with the same
// settings as the song's engine) plays a growing, open-ended "song" whose events are what the input devices deliver.
// A live event is appended with the time it arrived (arrival + 0) and the engine's worker is woken, so the event goes
// through exactly the gates, queue, rate model, overflow policy and priority code a song's events go through. The
// song's engine is never touched: with MIDI In off no session exists and nothing in the song path differs.
//
// Threads: a device's callback (driver thread) -> on_*_message -> one short critical section that timestamps the
// message and appends it (or, while the live engine is being restarted, puts it in a small bounded waiting list) ->
// wake the live engine's worker. The callback never calls a MIDI output. Both engines send through a SharedOutput so
// that two worker threads never call the one real output at the same time.
#pragma once

#include "midibn/engine/playback_engine.h"
#include "midibn/event_store.h"
#include "midibn/midi_input.h"
#include "midibn/midi_output.h"
#include "midibn/models/model_base.h"
#include "midibn/platform.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace midibn {
namespace app {

// ------------------------------------------------------------------ the shared output

// One real output used by two engines (the song's and the live one). Every call is serialized by one mutex. The live
// engine's reset / panic (it ends when MIDI In is turned off, or restarts) only end the notes the live engine itself
// started, so a song that keeps playing is not silenced; the song engine's panic (its Stop) is the real panic and also
// ends a live note still held.
class SharedOutputHub : public std::enable_shared_from_this<SharedOutputHub> {
public:
    explicit SharedOutputHub(std::shared_ptr<platform::MidiOutput> real);
    const std::shared_ptr<platform::MidiOutput>& real() const { return real_; }
    std::shared_ptr<platform::MidiOutput> song_view();
    std::shared_ptr<platform::MidiOutput> live_view();

private:
    class View;
    friend class View;
    std::shared_ptr<platform::MidiOutput> real_;
    std::mutex mutex_;
    std::array<std::array<uint8_t, 16>, 16> live_held_{};   // [channel][note / 8] bit set = a live note is on
    std::atomic<uint64_t> live_sends_{ 0 };   // messages the live view sent (the song view's sends_by_others)
    std::atomic<int> song_silencing_{ 0 };   // DD-629: the song's reset or silencing holds mutex_ (a synth's reset can take seconds)
    std::atomic<bool> live_released_{ false };   // the live engine is stopping: its sender stops waiting for that
    std::weak_ptr<platform::MidiOutput> song_view_;
    std::weak_ptr<platform::MidiOutput> live_view_;
};

// true while the calling thread is inside a send of the hub's live view (MIDI In), false otherwise (the
// song's view, or any other caller). An output that queues its MIDI with a fixed delay (Android's built-in synth) uses it
// to let a played key through at once instead of waiting for the file playback's delay.
bool live_send_active();

// "Live notes skip the song's queue" (default true). Process-wide, set by the player's controller (remembered setting) and read by
// the built-in synth's output on the live engine's thread: on = a played key goes to the synth's own live queue and sounds at the next audio
// block; off = it joins the song's event buffer like a song message. Outputs other than the built-in synth ignore it.
bool live_skips_queue();
void set_live_skips_queue(bool skip);

// ------------------------------------------------------------------ the growing live source

// Append-only, readable by the engine's worker while the driver threads append. Index count() - 1 is always a
// far-future placeholder that is never sent, so the worker always has a "next event" to wait for; an appended event
// takes the placeholder's index and the placeholder moves up by one.
class LiveEventStore : public models::EventViewStore, public engine::LivePayloadSource {
public:
    static constexpr int32_t kSegmentEvents = 4096;
    static constexpr int32_t kMaxSegments = 256;
    static constexpr int32_t kCapacity = kSegmentEvents * kMaxSegments;   // 1,048,576 events per run
    static constexpr int64_t kFarFutureMicroseconds = 10000000000000LL;

    LiveEventStore();
    ~LiveEventStore() override;
    // Producers only, one at a time (the session's mutex). False when the store is full.
    bool append(int64_t micros, uint8_t status, uint8_t data1, uint8_t data2, const uint8_t* sysex, size_t sysexLength,
        int source);
    int32_t appended() const { return appended_.load(std::memory_order_acquire); }
    int32_t count() const override { return appended() + 1; }
    models::EventView at(int32_t index) const override;
    void copy_payload(int32_t sourceIndex, uint8_t* destination, size_t length) const override;

private:
    struct Segment;
    std::array<std::atomic<Segment*>, kMaxSegments> segments_;
    std::atomic<int32_t> appended_{ 0 };
};

// ------------------------------------------------------------------ statistics

// what one chosen input device is doing right now (the MIDI In window and the main window show it).
struct LiveInputDeviceStatus {
    enum class State {
        Listening,      // open and delivering
        NotConnected,   // the device is not in the system's list (unplugged, switched off); it is picked up again when it appears
        Reconnecting,   // the device is there but could not be opened (yet); the session tries again with growing pauses
    };
    std::string name;
    State state = State::NotConnected;
    std::string detail;   // one plain sentence
};

struct LiveInputStats {
    bool running = false;
    int open_devices = 0;
    int64_t resent_state = 0;      // controller / instrument messages re-sent to a newly chosen output (counted in `received`)
    int64_t received = 0;          // messages that arrived (after the timing filter)
    int64_t played = 0;            // sent to the output
    int64_t dropped = 0;           // not played: the processing model's drops and limits, plus lost at the input
    int64_t lost_at_input = 0;     // part of `dropped`: the input queue was full, or the driver reported a lost message
    int64_t ignored_timing = 0;    // clock and active-sensing messages, filtered by default (not part of `received`)
    int64_t queue_length = 0;
    int64_t current_lag_microseconds = 0;
    int64_t maximum_lag_microseconds = 0;
};

// what MIDI In's own engine played and dropped while "Live notes skip the song's queue" was
// off, since the session was made (never lower). The controller adds what was gained since the song's last statistics
// reset to the song's Statistics. Fields in the order of PlaybackSnapshot: processed, dropped, gate filtered, attack
// limit (rejected, suppressed releases), output rate limit (rejected attacks, suppressed releases, other messages).
struct SharedLiveCounts {
    static const int kFields = 8;
    int64_t field[kFields] = {};
};

// ------------------------------------------------------------------ the session

class LiveInputSession : public platform::MidiInputSink {
public:
    struct Environment {
        std::shared_ptr<platform::EngineServices> services;                       // for the live engine
        std::function<std::vector<platform::InputDeviceInfo>()> list_inputs;
        std::function<std::unique_ptr<platform::MidiInput>()> create_input;
    };
    explicit LiveInputSession(const Environment& environment);
    ~LiveInputSession() override;

    std::vector<platform::InputDeviceInfo> devices() const;

    // Turns live playback on: starts the live engine on `real`, copying the song engine's settings, and opens the chosen
    // input devices. `device_names` are the names of the chosen devices (none is allowed: MIDI In then waits).:
    // a device that is absent or cannot be opened does not fail the start; the session keeps trying (see maintain) and
    // reports the real state in input_status().
    bool start(const std::shared_ptr<platform::MidiOutput>& real, engine::ProcessingMode mode, engine::PlaybackEngine& song_engine,
        const std::vector<std::string>& device_names, std::string& error, bool hold_input = false);
    // (review finding 5): start(..., hold_input = true) is used while a song plays straight on `real`: arriving
    // MIDI waits (as during an output change) until the song has been moved onto the shared output, so the live engine and the
    // song's sending thread never call `real` at the same time (an output's sending state, such as the KDMAPI output's
    // collected messages, belongs to one sending thread). release_input_hold() then plays what arrived meanwhile, in order;
    // call it after the move, also when the move failed.
    void release_input_hold();
    void stop();
    // the chosen devices changed while MIDI In is on (no restart of the live engine).
    void set_wanted_devices(const std::vector<std::string>& device_names);
    // The system reported that devices came or went (WM_DEVICECHANGE, ...): look at the list at the next maintain.
    void devices_changed() { rescan_now_.store(1); }
    // One entry per chosen device (and per extra device of the same name), in the order of the choice.
    std::vector<LiveInputDeviceStatus> input_status() const;
    // A short phrase when something is not working ("waiting for an input device", "reconnecting Keystation 49"), empty when all
    // chosen devices are listening.
    std::string status_summary() const;
    bool running() const { return running_; }
    // The output the song's engine must be started with while MIDI In is on. A different `real` (the output was
    // changed or reopened) restarts the live engine on it.
    std::shared_ptr<platform::MidiOutput> bind_output(const std::shared_ptr<platform::MidiOutput>& real);
    // stops the live engine (its worker has returned and released its notes when this returns) so the real
    // output can be closed safely; arriving MIDI is held meanwhile. The next bind_output starts the engine again (also
    // on the same output object, which may have been closed and reopened). Without it the output was closed on the
    // window thread while the live worker was still sending to it: a crash inside the driver (ticking Direct WinMM
    // while MIDI was arriving).
    void detach_output();
    const std::shared_ptr<platform::MidiOutput>& real_output() const;
    // Called from the controller's refresh: copies changed settings, restarts for a changed mode, a failed run, or a
    // nearly full store (when idle).
    void maintain(engine::PlaybackEngine& song_engine, engine::ProcessingMode mode);
    LiveInputStats stats();
    SharedLiveCounts shared_counts() const { return shared_counts_; }   // control thread
    // A plain sentence when an input device was lost or the live engine failed (empty when all is well). Cleared when read.
    std::string take_problem();

    // platform::MidiInputSink (driver threads)
    void on_short_message(int source, uint32_t packed) override;
    void on_long_data(int source, const uint8_t* data, size_t length) override;
    void on_input_error(int source) override;
    void on_input_lost(int source, const std::string& message) override;

    // Tests: filter clock / active sensing (default true).
    void set_filter_timing(bool on) { filter_timing_.store(on ? 1 : 0); }

private:
    struct Waiting {
        int64_t stamp = 0;
        uint8_t status = 0, data1 = 0, data2 = 0;
        int source = 0;
        std::vector<uint8_t> sysex;
    };
    void accept(int source, uint8_t status, uint8_t data1, uint8_t data2, const uint8_t* sysex, size_t sysexLength);
    bool restart_engine(engine::ProcessingMode mode, engine::PlaybackEngine& song_engine);
    bool start_engine_locked(engine::ProcessingMode mode, std::string& error);
    void copy_settings(engine::PlaybackEngine& song_engine, engine::ProcessingMode mode);
    // DD-629: what a run of the live engine reads only when it starts: which loop it runs, and the loop's numbers (the
    // forward-only queue's length; the interval gates' interval and polyphony limit). A change needs a restart (maintain).
    struct RunSettings { int loop = 0; int32_t limit = 0; int64_t interval = 0; };
    static RunSettings run_settings(engine::PlaybackEngine& settings, engine::ProcessingMode mode);
    RunSettings run_started_with_;
    RunSettings run_wanted_;            // a number changed since the start, and since when it has stayed the same
    int64_t run_wanted_stamp_ = 0;
    void bank_statistics();
    void sample_shared_counts(const engine::PlaybackSnapshot& snap);   //
    int64_t shared_last_[SharedLiveCounts::kFields] = {};   // this engine run's figures at the last sample
    SharedLiveCounts shared_counts_;
    int64_t micros_since_origin(int64_t stamp) const;
    void close_inputs();

    // ---- the chosen input devices (one slot each), kept open by themselves
    // A slot belongs to one device (name + the position among devices of the same name). The driver threads only touch the atomic
    // members of their slot; everything else is changed on the controller's thread (start, stop, maintain, set_wanted_devices).
    struct InputSlot {
        bool used = false;
        std::string name;
        int ordinal = 0;                               // 0 for the first device of that name
        std::unique_ptr<platform::MidiInput> input;    // null while the device is absent or being retried
        LiveInputDeviceStatus::State state = LiveInputDeviceStatus::State::NotConnected;
        std::string detail;
        int64_t next_attempt = 0;                      // clock ticks
        int failures = 0;
        bool problem_reported = false;
        std::atomic<int> lost{ 0 };                    // the driver closed it (MIM_CLOSE) or it went away
        std::atomic<int> errors_since_good{ 0 };       // receive errors since the last good message
        std::atomic<int64_t> last_message_stamp{ 0 };  // clock ticks of the last message of any kind (also active sensing)
        std::atomic<int> saw_sensing{ 0 };             // the device sends active sensing: silence for a second means it stalled
    };
    static const int kMaxInputs = 16;
    void maintain_inputs(bool force);
    void open_slot(InputSlot& slot, uint32_t device_id, int tag, int64_t now);
    void close_slot(InputSlot& slot);
    void note_channel_state_locked(uint8_t status, uint8_t data1, uint8_t data2);   // mutex_ held
    void replay_channel_state_locked();                                              // mutex_ held, new store only

    Environment env_;
    engine::PlaybackEngine engine_;
    std::shared_ptr<SharedOutputHub> hub_;
    std::array<InputSlot, kMaxInputs> slots_;
    std::vector<std::string> wanted_;
    int64_t next_scan_stamp_ = 0;
    std::atomic<int> rescan_now_{ 0 };
    mutable std::mutex status_mutex_;
    std::vector<LiveInputDeviceStatus> status_;     // copy for input_status() (written by maintain_inputs)
    std::shared_ptr<LiveEventStore> store_;
    engine::ProcessingMode mode_ = engine::ProcessingMode::Queue;
    bool running_ = false;
    bool detached_ = false;   // detach_output() stopped the engine; bind_output restarts it
    int64_t origin_stamp_ = 0;
    int64_t frequency_ = 1;

    std::mutex mutex_;                      // guards store_ / waiting_ / restarting_ / origin_stamp_ / sysex_
    bool restarting_ = false;
    // with "Live notes skip the song's queue" off, keys go into the song engine's run through
    // this feed while it plays (attached by maintain/start; the song engine closes it through close_shared_run).
    std::shared_ptr<engine::SharedLiveFeed> feed_ = std::make_shared<engine::SharedLiveFeed>();
    engine::PlaybackEngine* shared_engine_ = nullptr;   // the song engine the feed is attached to (control thread)
    void sync_shared_attach(engine::PlaybackEngine* song_engine);
    void close_shared_run(engine::SharedLiveFeed::Owner owner);
    bool input_held_ = false;               // start(hold_input) holds arriving MIDI until release_input_hold()
    std::vector<Waiting> waiting_;
    std::array<std::vector<uint8_t>, 16> sysex_;   // per device, a System Exclusive message being assembled

    // (step 1.6): the controller / instrument state the live playing has set, per channel, so a newly chosen output gets it
    struct ChannelShadow {
        int program = -1;
        int bend = -1;           // 14-bit value, -1 = never set
        int pressure = -1;
        int16_t cc[128];         // -1 = never set
        ChannelShadow() { for (int i = 0; i < 128; ++i) cc[i] = -1; }
    };
    std::array<ChannelShadow, 16> channel_;
    // (review F3): keys whose Note On went to the song engine's run and whose release has not arrived yet
    // (under mutex_); turning MIDI In off ends them through the same queue, behind their Note On.
    std::array<std::array<bool, 128>, 16> shared_held_{};
    std::array<uint8_t, 16> shared_pedals_{};   // pedals (64, 66, 67) pressed into the song's run, by channel
    // keys and pedals (bits as shared_pedals_) whose press went to MIDI In's own engine; their release
    // goes there too instead of waiting behind the song's queue (a key pressed during a preserved Pause, released later).
    std::array<std::array<bool, 128>, 16> own_held_{};
    std::array<uint8_t, 16> own_pedals_{};
    // the bit of a pedal (Sustain 64 = 1, Sostenuto 66 = 2, Soft 67 = 4) a message changes, else 0.
    static int pedal_bit(uint8_t status, uint8_t data1)
    { return (status & 0xF0u) != 0xB0u ? 0 : data1 == 64 ? 1 : data1 == 66 ? 2 : data1 == 67 ? 4 : 0; }
    bool play_own_locked(int64_t stamp, int source, uint8_t status, uint8_t data1, uint8_t data2, const uint8_t* sysex,
        size_t sysexLength);
    bool shared_stopped_ = false;   // MIDI In is off: what a closing run hands back is not played (under mutex_)
    void end_shared_notes();
    bool replay_state_ = false;             // the next start of the live engine begins with the stored state
    std::atomic<int64_t> resent_state_{ 0 };

    // banked from earlier runs of the live engine (a restart starts the engine's own counters again)
    int64_t banked_played_ = 0, banked_dropped_ = 0;
    int64_t banked_max_lag_ = 0;
    std::atomic<int64_t> received_{ 0 };
    std::atomic<int64_t> lost_at_input_{ 0 };
    std::atomic<int64_t> ignored_timing_{ 0 };
    std::atomic<int> filter_timing_{ 1 };
    std::atomic<int> engine_failed_{ 0 };
    std::mutex problem_mutex_;
    std::string problem_;
    int64_t last_retry_stamp_ = 0;
};

} // namespace app
} // namespace midibn

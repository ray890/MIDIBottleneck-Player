// The output of the Android player: one midibn::platform::MidiOutput over every MIDI route the app offers.
//
// Header only and free of JNI so the native tests can use it with a stand-in catalog (platform/android/route/tests).
//
// Division of work:
//   * device list and open/close go to a RouteCatalog (in the app: the Java side, player_jni.cpp's JavaCatalog). They run
//     rarely and on the thread of the controller (the UI thread) or a worker.
//   * every send, the batching, reset and panic go straight to midibn::android::current_route_output() (the shared
//     BatchingOutput, C++ all the way to the AMidi port, or one JNI call per burst for the Java route): no JNI call per
//     message from this class.
//
// Device ids: (route << 16) | device index within that route. Names are the names the routes give.
#pragma once

#include "midibn/midi_output.h"
#include "busy_hold.h"
#include "route_targets.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace midibn {
namespace android {

class RouteCatalog {
public:
    virtual ~RouteCatalog() {}
    // Number of routes whose devices are listed, in list order.
    virtual size_t route_count() = 0;
    // Fresh reading of the device names of one route.
    virtual std::vector<std::string> list_devices(size_t route) = 0;
    // Opens one device (may block for seconds). On success the route has attached its BatchingOutput as
    // current_route_output() and the result is empty; otherwise it is the plain-sentence reason. `name` is the name the
    // device had in the list; the catalog uses it to find the device again when the list changed meanwhile.
    virtual std::string open_device(size_t route, size_t index, const std::string& name) = 0;
    // Closes the open device of that route, if any.
    virtual void close_route(size_t route) = 0;
    // True when the output that just failed was lost because its device was unplugged (not a failing cable). Asked on the UI
    // thread when playback stopped with an output failure. Default: no.
    virtual bool output_unplugged() { return false; }
    // a new song starts on the open output, or its figures start again (a jump, Reset statistics). Any thread. Default: nothing.
    virtual void restart_level_meter() {}
    // the player's statistics start again (Play after Stop, a jump, Reset statistics): the built-in synths' own figures too. Any thread.
    virtual void restart_statistics() {}
};

// how many times the player's statistics have started again since the app started; the Java figures follow it (PlayerHost.refresh).
inline std::atomic<uint32_t>& statistics_restarts() { static std::atomic<uint32_t> n{0}; return n; }

class RoutedOutput : public platform::MidiOutput {
public:
    explicit RoutedOutput(std::shared_ptr<RouteCatalog> catalog) : catalog_(std::move(catalog)) {}

    static uint32_t make_id(size_t route, size_t index) { return static_cast<uint32_t>((route << 16) | (index & 0xFFFF)); }
    static size_t route_of(uint32_t id) { return id >> 16; }
    static size_t index_of(uint32_t id) { return id & 0xFFFF; }

    const char* backend_name() const override { return "Android MIDI"; }

    std::vector<platform::OutputDeviceInfo> enumerate() const override
    {
        std::vector<platform::OutputDeviceInfo> result;
        names_.clear();
        const size_t routes = catalog_->route_count();
        for (size_t r = 0; r < routes; ++r) {
            const std::vector<std::string> list = catalog_->list_devices(r);
            for (size_t i = 0; i < list.size(); ++i) {
                platform::OutputDeviceInfo info;
                info.device_id = make_id(r, i);
                info.name = list[i].empty() ? "MIDI output " + std::to_string(result.size()) : list[i];
                names_.push_back(std::make_pair(info.device_id, info.name));
                result.push_back(info);
            }
        }
        return result;
    }

    platform::OutputStatus open(uint32_t device_id) override
    {
        // The controller calls open() at every Play and keeps the output across Stop (the project's working rules). Asking for the
        // device that is already open must not close it first: the catalog answers at once when the device is open and
        // usable, and reopens it itself (the routes close before they open) when it was lost. Closing here shut the USB
        // device at every Play after a Stop, and the reopen was then still running ("the output is still opening").
        const bool sameDevice = open_ && device_id_ == device_id;
        // A different device: forget the old one here but do not close its route. The catalog closes whatever is open when
        // it opens the new device, and it may already have opened the new device ahead of Play (closing the
        // route here shut that new device, so the next Play found it closed and failed with "still opening").
        if (open_ && !sameDevice) { open_ = false; set_out(nullptr); }
        std::string name;
        for (size_t i = 0; i < names_.size(); ++i)
            if (names_[i].first == device_id) name = names_[i].second;
        const std::string error = catalog_->open_device(route_of(device_id), index_of(device_id), name);
        if (!error.empty())
            return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, error);
        set_out(current_route_output());
        const std::shared_ptr<BatchingOutput> now = cur();
        if (!now || !now->is_open())
            return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The MIDI device could not be opened.");
        route_ = route_of(device_id);
        device_id_ = device_id;
        open_ = true;
        return platform::OutputStatus::success();
    }

    platform::OutputStatus close() override
    {
        if (open_) catalog_->close_route(route_);
        open_ = false;
        set_out(nullptr);
        return platform::OutputStatus::success();
    }

    bool is_open() const override { const std::shared_ptr<BatchingOutput> o = cur(); return open_ && o && o->is_open(); }

    platform::OutputStatus send_short(uint32_t packed) override
    {
        platform::OutputStatus failure;
        if (try_send_short(packed, failure)) return platform::OutputStatus::success();
        return failure;
    }

    bool try_send_short(uint32_t packed, platform::OutputStatus& failure) override
    {
        const std::shared_ptr<BatchingOutput> o = cur();
        if (!o) { failure = not_open(); return false; }
        return o->try_send_short(packed, failure);
    }

    // the route output's group hand-over, passed on (one reference count per group instead of per message).
    bool takes_short_groups() const override { const std::shared_ptr<BatchingOutput> o = cur(); return o && o->takes_short_groups(); }
    bool try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure) override
    {
        const std::shared_ptr<BatchingOutput> o = cur();
        if (!o) { failure = not_open(); return false; }
        return o->try_send_short_group(packed, count, processed, failure);
    }

    platform::OutputStatus send_long(const output::SystemExclusiveEvent& fragment) override
    {
        const std::shared_ptr<BatchingOutput> o = cur();
        return o ? o->send_long(fragment) : not_open();
    }

    platform::OutputStatus reset() override { const auto o = cur(); return o ? o->reset() : platform::OutputStatus::success(); }
    platform::OutputStatus panic() override { const auto o = cur(); return o ? o->panic() : platform::OutputStatus::success(); }
    bool sysex_supported() const override { return true; }
    std::string sysex_disabled_reason() const override { return std::string(); }
    void set_source_file(const std::string& path_utf8) override { if (const auto o = cur()) o->set_source_file(path_utf8); }
    std::string path_description() const override { const auto o = cur(); return o ? o->path_description() : std::string(); }
    // The player holds its own sending while the BASSMIDI Synth companion reports BUSY (busy_hold.h): the wait comes
    // before the output takes its guard, so a Stop can still reach it; a wait is over after 2 s at most.
    void begin_send_batch() override { BusyHold::get().wait(); if (const auto o = cur()) o->begin_send_batch(); }
    void end_send_batch() override { if (const auto o = cur()) o->end_send_batch(); }
    void flush_send_batch() override { if (const auto o = cur()) o->flush_send_batch(); }
    // Stop/Pause/seek/close let a sender waiting in the built-in synth's event buffer go (also with "no limit").
    void release_blocked_sender() override { if (const auto o = cur()) o->release_blocked_sender(); }
    void resume_blocked_sender() override { if (const auto o = cur()) o->resume_blocked_sender(); }
    // the FM page's PEAK and count start again (the output stays open from song to song), as on Windows
    void new_song_started() override { catalog_->restart_level_meter(); }
    void restart_statistics() override { catalog_->restart_statistics(); statistics_restarts().fetch_add(1); }

private:
    static platform::OutputStatus not_open()
    {
        return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "No MIDI output device is open.");
    }

    std::shared_ptr<RouteCatalog> catalog_;
    // What the last enumerate() returned (id and name), so open() can tell the catalog the name of the device.
    mutable std::vector<std::pair<uint32_t, std::string>> names_;
    // The output captured at open (== current_route_output() then): the engine thread reads it without a lock. The
    // engine is stopped whenever open/close run (controller contract).
    // (review B-1): a close on the controller thread can run while a sender is between reading and using it, so
    // every read takes its own reference with std::atomic_load (it keeps the output alive for the whole call) and every write
    // uses std::atomic_store. Smallest change: no lock of our own on the send path, one reference count per call.
    std::shared_ptr<BatchingOutput> out_;
    std::shared_ptr<BatchingOutput> cur() const { return std::atomic_load(&out_); }
    void set_out(std::shared_ptr<BatchingOutput> value) { std::atomic_store(&out_, std::move(value)); }
    size_t route_ = 0;
    uint32_t device_id_ = 0;
    std::atomic<bool> open_{false};   // read by is_open() on the sending thread, so atomic like out_
};

} // namespace android
} // namespace midibn

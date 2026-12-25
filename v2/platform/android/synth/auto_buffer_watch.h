// the "Automatic" box beside Sound buffer on Android (project decision part 2), for the built-in Sonivox and FM. Off by
// default. The rule and its numbers are the shared ones (midibn/auto_sound_buffer.h); this file only collects its readings. The synths'
// watchdog threads ask four times a second; the sound thread reads one flag per callback while the box is off.
#pragma once

#include <atomic>
#include <cstdint>

#include "midibn/auto_sound_buffer.h"

namespace midibn {
namespace android {

// Above 0 while a soundfont or an FM sound file is read (either synth): sound gaps during it and in the two seconds after do not count.
inline std::atomic<int>& auto_buffer_loads() { static std::atomic<int> n{0}; return n; }
struct AutoBufferLoad {
    AutoBufferLoad() { auto_buffer_loads().fetch_add(1); }
    ~AutoBufferLoad() { auto_buffer_loads().fetch_sub(1); }
};

class AutoBufferWatch {
public:
    bool on() const { return on_.load(std::memory_order_relaxed); }
    void set_on(bool on) { on_.store(on); }
    void jump() { jumps_.fetch_add(1, std::memory_order_relaxed); }   // a jump, Stop, Pause or new song
    void rendered(int64_t spent_us, int64_t audio_us)                  // sound thread, only while on()
    {
        busy_us_.fetch_add(spent_us > 0 ? static_cast<uint64_t>(spent_us) : 0, std::memory_order_relaxed);
        audio_us_.fetch_add(audio_us > 0 ? static_cast<uint64_t>(audio_us) : 0, std::memory_order_relaxed);
    }
    uint32_t raises() const { return raises_.load(); }   // +1 at every raise: the app saves the new value
    void raised() { raises_.fetch_add(1); }

    // Before the watchdog of a newly opened output starts: no earlier gap counts.
    void opened() { rule_.reset(); used_ = false; }

    // The watchdog thread: true about every 250 ms while the box is on (`every` = its looks in that time).
    bool due(unsigned every)
    {
        if (!on_.load(std::memory_order_relaxed)) { if (used_) { rule_.reset(); used_ = false; } return false; }
        return ++looks_ % (every ? every : 1) == 0;
    }
    // now_ms, gaps, devices, setting_ms, ahead_ms and sounding come from the synth; the rest is added here. 0 = no change.
    int step(AutoSoundBuffer::Reading r)
    {
        used_ = true;
        if (auto_buffer_loads().load() > 0) jump();
        r.busy_us = busy_us_.load();
        r.audio_us = audio_us_.load();
        r.jumps = jumps_.load();
        return rule_.step(r);
    }

    // Sonivox has three lengths instead of milliseconds (scale 1, 2, 4 of normal_ms): the next one that is longer than what the output
    // already keeps ready (point 4 of the rule: Android can keep more than "Normal" or "Larger" ask for, and then a step to a length it
    // already has would only interrupt the sound). 0 = none.
    static int next_scale(int scale, int normal_ms, int ahead_ms)
    {
        for (int s = scale < 1 ? 2 : scale * 2; s <= 4; s *= 2) if (normal_ms * s > ahead_ms) return s;
        return 0;
    }

private:
    std::atomic<bool> on_{false};
    std::atomic<uint64_t> busy_us_{0}, audio_us_{0}, jumps_{0};
    std::atomic<uint32_t> raises_{0};
    AutoSoundBuffer rule_;   // the watchdog thread only, as the two below
    bool used_ = false;
    unsigned looks_ = 0;
};

// Sonivox's box: its output is made anew at every opening, the box stays (FM has one output for the whole process, which holds its own).
inline AutoBufferWatch& sonivox_auto_buffer() { static AutoBufferWatch w; return w; }

} // namespace android
} // namespace midibn

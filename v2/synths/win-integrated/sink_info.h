// What a Windows synth sound output reports about itself (WasapiSink::Info, WaveOutSink::Info and ChosenSink::Info are this one type,
// so the synth code reads it the same way whichever output plays).
#pragma once
#include <cstdint>
#include <string>

namespace midibn {
namespace synths {

struct SinkInfo {
    std::string device;               // the playback device's name
    int rate = 0;
    bool is_float = false;
    uint32_t ahead_frames = 0;        // sound kept ready in the device
    uint32_t device_buffer_frames = 0;
    uint32_t period_us = 0;           // WASAPI: the engine's period; waveOut: one buffer (microseconds)
};

} // namespace synths
} // namespace midibn

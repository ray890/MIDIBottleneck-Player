// WinMM MIDI input (MIDI In, DD-231). XP-compatible (midiIn* exists on Windows XP). One object = one opened
// input device. The driver's callback only hands the message to the sink; it never calls a MIDI output.
#pragma once

#include "midibn/midi_input.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace midibn {
namespace win32 {

struct InputLongBuffer;

class WinMmMidiInput : public platform::MidiInput {
public:
    // The native entry points (handles and headers are passed as void*). The default table calls winmm; a test
    // replaces it with a fake device and drives on_native_message itself.
    struct Api {
        std::function<uint32_t(void** handle, uint32_t device, void* callback, void* instance)> open;
        std::function<uint32_t(void* handle, void* header, uint32_t size)> prepare_header;
        std::function<uint32_t(void* handle, void* header, uint32_t size)> add_buffer;
        std::function<uint32_t(void* handle, void* header, uint32_t size)> unprepare_header;
        std::function<uint32_t(void* handle)> start;
        std::function<uint32_t(void* handle)> stop;
        std::function<uint32_t(void* handle)> reset;
        std::function<uint32_t(void* handle)> close;
        std::function<std::wstring(uint32_t code)> error_text;
    };
    static Api native_api();
    static std::vector<platform::InputDeviceInfo> enumerate_devices();

    WinMmMidiInput();
    explicit WinMmMidiInput(const Api& api);
    ~WinMmMidiInput() override;
    WinMmMidiInput(const WinMmMidiInput&) = delete;
    WinMmMidiInput& operator=(const WinMmMidiInput&) = delete;

    const char* backend_name() const override { return "WinMM"; }
    std::vector<platform::InputDeviceInfo> enumerate() const override { return enumerate_devices(); }
    platform::OutputStatus open(uint32_t device_id, platform::MidiInputSink* sink, int source) override;
    platform::OutputStatus close() override;
    bool is_open() const override { return handle_ != nullptr; }

    // The driver's callback (MIM_* message, the instance pointer given to midiInOpen, the two parameters). Public so a
    // test with a fake Api can deliver messages.
    static void on_native_message(unsigned message, uintptr_t instance, uintptr_t param1, uintptr_t param2);
    void handle_message(unsigned message, uintptr_t param1, uintptr_t param2);
    void give_back(void* buffer);   // a MIDIHDR, back to the driver

private:
    Api api_;
    void* handle_ = nullptr;
    platform::MidiInputSink* sink_ = nullptr;
    int source_ = 0;
    std::atomic<int> closing_{ 0 };
    std::vector<std::unique_ptr<InputLongBuffer>> buffers_;
};

} // namespace win32
} // namespace midibn

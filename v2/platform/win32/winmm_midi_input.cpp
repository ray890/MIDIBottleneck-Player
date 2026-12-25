// WinMM MIDI input: see winmm_midi_input.h.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include "winmm_midi_input.h"

#include <cstring>
#include <new>

namespace midibn {
namespace win32 {

struct InputLongBuffer {
    MIDIHDR header;
    std::vector<uint8_t> data;
    bool prepared = false;
    InputLongBuffer() : data(8192) { std::memset(&header, 0, sizeof(header)); }
};

namespace {

// the inputs a driver may call. The driver gets a number that is never used twice, not the object's address: a driver that
// does not close (an unplugged device) can go on sending when the object is gone or when a new one lies at the same address.
struct OpenInputs {
    struct Entry { uintptr_t ticket; WinMmMidiInput* input; int inside; };   // inside: calls of the driver being handled now
    CRITICAL_SECTION lock;
    std::vector<Entry> list;
    uintptr_t last_ticket = 0;   // counts up from 1; an address is never that small
    OpenInputs() { InitializeCriticalSection(&lock); }
    Entry* find(uintptr_t ticket)   // (tests also name an input by its address)
    {
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].ticket == ticket || reinterpret_cast<uintptr_t>(list[i].input) == ticket) return &list[i];
        return nullptr;
    }
};
OpenInputs& open_inputs() { static OpenInputs* inputs = new OpenInputs(); return *inputs; }   // kept to the end: a driver may still call

uintptr_t add_open_input(WinMmMidiInput* input)   // throws std::bad_alloc
{
    OpenInputs& all = open_inputs();
    EnterCriticalSection(&all.lock);
    try { all.list.push_back(OpenInputs::Entry{ all.last_ticket + 1, input, 0 }); }
    catch (...) { LeaveCriticalSection(&all.lock); throw; }
    const uintptr_t ticket = ++all.last_ticket;
    LeaveCriticalSection(&all.lock);
    return ticket;
}

// From here on no call of the driver reaches the input; one being handled now is waited for, at most half a second.
void remove_open_input(WinMmMidiInput* input)
{
    OpenInputs& all = open_inputs();
    for (int attempt = 0;; ++attempt) {
        EnterCriticalSection(&all.lock);
        OpenInputs::Entry* e = all.find(reinterpret_cast<uintptr_t>(input));
        const bool busy = e != nullptr && e->inside > 0 && attempt < 50;
        if (e != nullptr && !busy) all.list.erase(all.list.begin() + (e - all.list.data()));
        LeaveCriticalSection(&all.lock);
        if (!busy) return;
        Sleep(10);
    }
}

std::string wide_to_utf8(const wchar_t* text)
{
    if (text == nullptr || *text == 0) return std::string();
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 1) return std::string();
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], bytes, nullptr, nullptr);
    out.resize(static_cast<size_t>(bytes - 1));
    return out;
}

std::wstring native_error_text(uint32_t code)
{
    wchar_t buffer[256] = {};
    if (midiInGetErrorTextW(code, buffer, 255) != MMSYSERR_NOERROR) return L"MIDI input error " + std::to_wstring(code);
    return buffer;
}

void CALLBACK native_callback(HMIDIIN, UINT message, DWORD_PTR instance, DWORD_PTR param1, DWORD_PTR param2)
{
    WinMmMidiInput::on_native_message(message, instance, param1, param2);
}

platform::OutputStatus failed(const WinMmMidiInput::Api& api, const char* what, uint32_t code)
{
    std::wstring text = api.error_text ? api.error_text(code) : native_error_text(code);
    return platform::OutputStatus::failure(platform::OutputErrorKind::Win32,
        std::string("The MIDI input device could not be ") + what + ".\n\nDetails: " + wide_to_utf8(text.c_str()) + " (code " +
        std::to_string(code) + ")", static_cast<int32_t>(code));
}

} // namespace

WinMmMidiInput::Api WinMmMidiInput::native_api()
{
    Api api;
    api.open = [](void** handle, uint32_t device, void* callback, void* instance) {
        HMIDIIN h = nullptr;
        UINT r = midiInOpen(&h, device, reinterpret_cast<DWORD_PTR>(callback), reinterpret_cast<DWORD_PTR>(instance), CALLBACK_FUNCTION);
        *handle = h;
        return static_cast<uint32_t>(r);
    };
    api.prepare_header = [](void* h, void* hdr, uint32_t size) { return static_cast<uint32_t>(midiInPrepareHeader(static_cast<HMIDIIN>(h), static_cast<MIDIHDR*>(hdr), size)); };
    api.add_buffer = [](void* h, void* hdr, uint32_t size) { return static_cast<uint32_t>(midiInAddBuffer(static_cast<HMIDIIN>(h), static_cast<MIDIHDR*>(hdr), size)); };
    api.unprepare_header = [](void* h, void* hdr, uint32_t size) { return static_cast<uint32_t>(midiInUnprepareHeader(static_cast<HMIDIIN>(h), static_cast<MIDIHDR*>(hdr), size)); };
    api.start = [](void* h) { return static_cast<uint32_t>(midiInStart(static_cast<HMIDIIN>(h))); };
    api.stop = [](void* h) { return static_cast<uint32_t>(midiInStop(static_cast<HMIDIIN>(h))); };
    api.reset = [](void* h) { return static_cast<uint32_t>(midiInReset(static_cast<HMIDIIN>(h))); };
    api.close = [](void* h) { return static_cast<uint32_t>(midiInClose(static_cast<HMIDIIN>(h))); };
    api.error_text = native_error_text;
    return api;
}

std::vector<platform::InputDeviceInfo> WinMmMidiInput::enumerate_devices()
{
    std::vector<platform::InputDeviceInfo> list;
    const UINT count = midiInGetNumDevs();
    for (UINT id = 0; id < count; ++id) {
        MIDIINCAPSW caps;
        std::memset(&caps, 0, sizeof(caps));
        platform::InputDeviceInfo info;
        info.device_id = id;
        if (midiInGetDevCapsW(id, &caps, sizeof(caps)) == MMSYSERR_NOERROR) info.name = wide_to_utf8(caps.szPname);
        if (info.name.empty()) info.name = "MIDI input " + std::to_string(id);
        list.push_back(info);
    }
    return list;
}

WinMmMidiInput::WinMmMidiInput() : api_(native_api()) {}
WinMmMidiInput::WinMmMidiInput(const Api& api) : api_(api) {}
WinMmMidiInput::~WinMmMidiInput() { close(); }

platform::OutputStatus WinMmMidiInput::open(uint32_t deviceId, platform::MidiInputSink* sink, int source)
{
    if (handle_ != nullptr) close();
    sink_ = sink;
    source_ = source;
    closing_.store(0);
    // all memory before the device is opened. When it ran out after the driver had a buffer, that buffer was freed while
    // the driver could still write a System Exclusive message into it.
    uintptr_t ticket = 0;
    try {
        for (int i = 0; i < 4; ++i) buffers_.push_back(std::unique_ptr<InputLongBuffer>(new InputLongBuffer()));
        ticket = add_open_input(this);
    }
    catch (const std::bad_alloc&) {
        buffers_.clear();
        return platform::OutputStatus::failure(platform::OutputErrorKind::OutOfMemory,
            "There is not enough memory to open the MIDI input device. Close other programs and try again.");
    }
    void* handle = nullptr;
    uint32_t r = api_.open(&handle, deviceId, reinterpret_cast<void*>(&native_callback), reinterpret_cast<void*>(ticket));
    if (r != 0) { remove_open_input(this); buffers_.clear(); return failed(api_, "opened (it may be in use by another program)", r); }
    handle_ = handle;
    for (auto& b : buffers_) {
        b->header.lpData = reinterpret_cast<LPSTR>(b->data.data());
        b->header.dwBufferLength = static_cast<DWORD>(b->data.size());
        r = api_.prepare_header(handle_, &b->header, sizeof(MIDIHDR));
        if (r == 0) {
            b->prepared = true;
            r = api_.add_buffer(handle_, &b->header, sizeof(MIDIHDR));
        }
        if (r != 0) { platform::OutputStatus s = failed(api_, "prepared for System Exclusive messages", r); close(); return s; }
    }
    r = api_.start(handle_);
    if (r != 0) { platform::OutputStatus s = failed(api_, "started", r); close(); return s; }
    return platform::OutputStatus::success();
}

platform::OutputStatus WinMmMidiInput::close()
{
    if (handle_ == nullptr) return platform::OutputStatus::success();
    closing_.store(1);                       // the callback stops handing buffers back
    void* handle = handle_;
    api_.stop(handle);
    uint32_t r = 0;
    for (int attempt = 0;; ++attempt) {
        api_.reset(handle);                  // returns the queued buffers
        for (auto& b : buffers_)
            if (b->prepared && api_.unprepare_header(handle, &b->header, sizeof(MIDIHDR)) != MIDIERR_STILLPLAYING) b->prepared = false;
        r = api_.close(handle);
        // a callback that was already past its look at closing_ can hand its buffer back after the reset above. Windows then
        // refuses to close the device, and it stayed in use (with the buffer's memory freed) until the program ended. So: take the buffer
        // back again. At most about half a second.
        if (r != MIDIERR_STILLPLAYING || attempt >= 50) break;
        Sleep(10);
    }
    remove_open_input(this);   // before anything a call of the driver uses goes away
    handle_ = nullptr;
    // The driver never let go: its buffers must stay valid (32 KB, once). also when the close failed for another reason
    // (an unplugged device: "no driver"), for each buffer the driver still held.
    for (auto& b : buffers_)
        if (r == MIDIERR_STILLPLAYING || (r != 0 && b->prepared)) (void)b.release();
    buffers_.clear();
    return r == 0 ? platform::OutputStatus::success() : failed(api_, "closed", r);
}

void WinMmMidiInput::on_native_message(unsigned message, uintptr_t instance, uintptr_t param1, uintptr_t param2)
{
    OpenInputs& all = open_inputs();
    EnterCriticalSection(&all.lock);
    OpenInputs::Entry* e = instance != 0 ? all.find(instance) : nullptr;
    WinMmMidiInput* const input = e != nullptr ? e->input : nullptr;
    if (e != nullptr) ++e->inside;
    LeaveCriticalSection(&all.lock);
    if (input == nullptr) return;
    input->handle_message(message, param1, param2);
    EnterCriticalSection(&all.lock);
    e = all.find(instance);
    if (e != nullptr) --e->inside;
    LeaveCriticalSection(&all.lock);
}

// Gives a buffer back to the driver for the next System Exclusive message.
void WinMmMidiInput::give_back(void* buffer)
{
    if (closing_.load() != 0 || handle_ == nullptr) return;
    static_cast<MIDIHDR*>(buffer)->dwBytesRecorded = 0;
    api_.add_buffer(handle_, buffer, sizeof(MIDIHDR));
}

void WinMmMidiInput::handle_message(unsigned message, uintptr_t param1, uintptr_t)
{
    switch (message) {
    case MIM_DATA:
    case MIM_MOREDATA:
        // memory that runs out in the player must not throw into Windows (the program ended): the message counts as lost.
        try { if (sink_ != nullptr && closing_.load() == 0) sink_->on_short_message(source_, static_cast<uint32_t>(param1)); }
        catch (const std::bad_alloc&) { sink_->on_input_error(source_); }
        break;
    case MIM_LONGDATA: {
        MIDIHDR* header = reinterpret_cast<MIDIHDR*>(param1);
        if (header == nullptr) break;
        try {
            if (sink_ != nullptr && closing_.load() == 0 && header->dwBytesRecorded > 0)
                sink_->on_long_data(source_, reinterpret_cast<const uint8_t*>(header->lpData), header->dwBytesRecorded);
        }
        catch (const std::bad_alloc&) { sink_->on_input_error(source_); }
        give_back(header);
        break;
    }
    case MIM_ERROR:
        if (sink_ != nullptr && closing_.load() == 0) sink_->on_input_error(source_);
        break;
    case MIM_LONGERROR:   // a broken System Exclusive message: Windows returns its buffer with this notice
        if (sink_ != nullptr && closing_.load() == 0) sink_->on_input_error(source_);
        // without this, four broken messages left the driver no buffer and every later System Exclusive message was lost
        if (param1 != 0) give_back(reinterpret_cast<MIDIHDR*>(param1));
        break;
    case MIM_CLOSE:
        if (sink_ != nullptr && closing_.load() == 0)
            sink_->on_input_lost(source_, "A MIDI input device was disconnected or closed by its driver. MIDI In keeps using the other inputs.");
        break;
    default:
        break;
    }
}

} // namespace win32
} // namespace midibn

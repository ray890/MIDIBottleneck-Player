// Part of review_win_tests.cpp (included once, inside its unnamed namespace): the program's name in the synth app, and MIDI input.
#pragma once

// ---- a program whose file name is long in UTF-8 (35 or more Chinese or Japanese letters): the synth app must still show a name for it ----
int child_connect(const wchar_t* prefix)
{
    Connection c(prefix);
    for (int i = 0; i < 40 && !c.connect(); ++i) Sleep(50);
    if (!c.connected()) return 3;
    Sleep(1500);
    return 0;
}
void test_long_program_name()
{
    const std::wstring prefix = make_prefix(L"name");
    Sink sink;
    RingHost host(prefix.c_str());
    std::string err;
    if (!host.create(L"C:\\none", err)) { std::printf("ERROR: %s\n", err.c_str()); ++g_errors; return; }
    host.start(&sink);
    wchar_t self[MAX_PATH], temp[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    GetTempPathW(MAX_PATH, temp);
    const std::wstring copy = std::wstring(temp) + std::wstring(40, L'\x66F2') + L".exe";   // 40 times one Chinese character (3 bytes each)
    if (!CopyFileW(self, copy.c_str(), FALSE)) { std::printf("ERROR: could not copy the test program (%lu)\n", GetLastError()); ++g_errors; return; }
    std::wstring cmd = L"\"" + copy + L"\" --child-connect " + prefix;
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(copy.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        std::printf("ERROR: the copy did not start (%lu)\n", GetLastError()); ++g_errors; DeleteFileW(copy.c_str()); return;
    }
    Connection look(prefix.c_str());
    Control* c = look.control();
    CHECK(wait_for([&] { return c && c->slots[0].state == kClaimed; }, 10000));
    const std::string name(c ? c->slots[0].exe : "");
    CHECK(!name.empty());
    CHECK(name.size() <= 103 && name.compare(0, 6, "\xE6\x9B\xB2\xE6\x9B\xB2") == 0 && name.size() % 3 == 0);   // whole characters only
    if (WaitForSingleObject(pi.hProcess, 10000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 9);
    WaitForSingleObject(pi.hProcess, 2000);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    for (int i = 0; i < 20 && !DeleteFileW(copy.c_str()); ++i) Sleep(50);
    host.stop();
}

// ---- MIDI input (winmm_midi_input.cpp), with a stand-in for winmm that follows its rules ----------------------------------------------
namespace fakein {
std::mutex m;
std::vector<MIDIHDR*> queued;        // buffers the driver holds
bool closed = false;
std::atomic<int> resets{ 0 };
std::atomic<bool> holdAdd{ false }, inAdd{ false };
uint32_t open(void** h, uint32_t, void*, void*) { *h = reinterpret_cast<void*>(8); return 0; }
uint32_t prepare(void*, void*, uint32_t) { return 0; }
uint32_t add(void*, void* h, uint32_t)
{
    if (holdAdd) {   // the callback's thread is held up here while another thread closes the input
        inAdd = true;
        const DWORD t0 = GetTickCount();
        while (resets == 0 && GetTickCount() - t0 < 2000) Sleep(1);
        holdAdd = false;
    }
    std::lock_guard<std::mutex> g(m);
    if (closed) return MMSYSERR_INVALHANDLE;
    queued.push_back(static_cast<MIDIHDR*>(h));
    return 0;
}
uint32_t unprepare(void*, void* h, uint32_t) { std::lock_guard<std::mutex> g(m); return std::find(queued.begin(), queued.end(), h) == queued.end() ? 0u : MIDIERR_STILLPLAYING; }
uint32_t start(void*) { return 0; }
uint32_t stop(void*) { return 0; }
uint32_t reset(void*) { { std::lock_guard<std::mutex> g(m); queued.clear(); } if (++resets == 1 && inAdd) Sleep(60); return 0; }
uint32_t close(void*) { std::lock_guard<std::mutex> g(m); if (!queued.empty()) return MIDIERR_STILLPLAYING; closed = true; return 0; }
midibn::win32::WinMmMidiInput::Api api()
{
    { std::lock_guard<std::mutex> g(m); queued.clear(); closed = false; }
    resets = 0; holdAdd = false; inAdd = false;
    midibn::win32::WinMmMidiInput::Api a;
    a.open = open; a.prepare_header = prepare; a.add_buffer = add; a.unprepare_header = unprepare;
    a.start = start; a.stop = stop; a.reset = reset; a.close = close;
    a.error_text = [](uint32_t) { return std::wstring(L"error"); };
    return a;
}
MIDIHDR* take() { std::lock_guard<std::mutex> g(m); if (queued.empty()) return nullptr; MIDIHDR* h = queued.front(); queued.erase(queued.begin()); return h; }
} // namespace fakein

struct InputSink : midibn::platform::MidiInputSink {
    std::atomic<int> longs{ 0 }, errors{ 0 };
    void on_short_message(int, uint32_t) override {}
    void on_long_data(int, const uint8_t*, size_t) override { ++longs; }
    void on_input_error(int) override { ++errors; }
    void on_input_lost(int, const std::string&) override {}
};

// A cable pulled in the middle of a System Exclusive message, or a broken one: Windows hands the buffer back with MIM_LONGERROR. After four
// of them the driver had no buffer left, and every later System Exclusive message was lost.
void test_input_buffers_after_errors()
{
    InputSink sink;
    midibn::win32::WinMmMidiInput in(fakein::api());
    CHECK(in.open(0, &sink, 0).ok());
    const uintptr_t self = reinterpret_cast<uintptr_t>(&in);
    for (int i = 0; i < 4; ++i) {
        MIDIHDR* h = fakein::take();
        if (!h) break;
        h->dwBytesRecorded = 5;
        midibn::win32::WinMmMidiInput::on_native_message(MIM_LONGERROR, self, reinterpret_cast<uintptr_t>(h), 0);
    }
    CHECK(sink.errors == 4);
    MIDIHDR* h = fakein::take();
    CHECK(h != nullptr);   // the driver still has a buffer for the next message
    if (h) {
        h->dwBytesRecorded = 6;
        midibn::win32::WinMmMidiInput::on_native_message(MIM_LONGDATA, self, reinterpret_cast<uintptr_t>(h), 0);
    }
    CHECK(sink.longs == 1);
    CHECK(in.close().ok());
}

// The input is closed at the moment its callback hands a buffer back: the driver must not keep a buffer whose memory is freed, and the
// device must really be closed (else it stays "in use" until the program ends).
void test_input_close_during_message()
{
    InputSink sink;
    midibn::win32::WinMmMidiInput in(fakein::api());
    CHECK(in.open(0, &sink, 0).ok());
    MIDIHDR* h = fakein::take();
    h->dwBytesRecorded = 6;
    fakein::holdAdd = true;
    std::thread callback([&] { midibn::win32::WinMmMidiInput::on_native_message(MIM_LONGDATA, reinterpret_cast<uintptr_t>(&in), reinterpret_cast<uintptr_t>(h), 0); });
    while (!fakein::inAdd) Sleep(1);
    CHECK(in.close().ok());
    callback.join();
    CHECK(fakein::closed);
    CHECK(fakein::take() == nullptr);
}

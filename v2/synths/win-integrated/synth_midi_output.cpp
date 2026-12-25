#include "synth_midi_output.h"
#include "settings_file_lock.h"

#include <windows.h>
#include <cstdio>
#include <cstdlib>

namespace midibn {
namespace synths {

// ---------------------------------------------------------------- IniFile

bool IniFile::load(const std::wstring& path)
{
    items_.clear();
    unread_ = false;
    const SettingsFileLock lock(path);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        unread_ = code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND;
        return false;
    }
    std::string bytes(1 << 20, '\0');
    DWORD got = 0;
    const BOOL read = ReadFile(f, &bytes[0], static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(f);
    if (!read) { unread_ = true; return false; }
    bytes.resize(got);
    size_t pos = 0;
    while (pos < bytes.size()) {
        size_t end = bytes.find('\n', pos);
        if (end == std::string::npos) end = bytes.size();
        std::string line = bytes.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && (line.back() == '\r')) line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0 || line[0] == '#') continue;
        set(line.substr(0, eq), line.substr(eq + 1));
    }
    return true;
}

bool IniFile::flush_now() { return GetKeyState(VK_LBUTTON) >= 0; }

bool IniFile::save(const std::wstring& path, bool flush) const
{
    if (unread_) return false;   // the file is there but could not be read: writing would throw the user's settings away
    const SettingsFileLock lock(path);
    std::string text = header_ + "\r\n";
    for (const auto& kv : items_) text += kv.first + "=" + kv.second + "\r\n";
    const std::wstring temp = path + L".tmp";
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) CreateDirectoryW(path.substr(0, slash).c_str(), nullptr);
    HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    BOOL ok = WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
    if (ok && flush) ok = FlushFileBuffers(f);   // on the disk before it replaces the old file (a power cut left an empty or damaged one), as settings.ini
    CloseHandle(f);
    if (!ok || wrote != text.size()) { DeleteFileW(temp.c_str()); return false; }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | (flush ? MOVEFILE_WRITE_THROUGH : 0))) { DeleteFileW(temp.c_str()); return false; }
    return true;
}

std::string IniFile::get(const std::string& key, const std::string& def) const
{
    for (const auto& kv : items_) if (kv.first == key) return kv.second;
    return def;
}

bool IniFile::has(const std::string& key) const
{
    for (const auto& kv : items_) if (kv.first == key) return true;
    return false;
}

int IniFile::get_int(const std::string& key, int def, int lo, int hi) const
{
    const std::string v = get(key);
    if (v.empty()) return def;
    char* end = nullptr;
    const long n = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str()) return def;
    return n < lo ? lo : (n > hi ? hi : static_cast<int>(n));
}

void IniFile::set(const std::string& key, const std::string& value)
{
    for (auto& kv : items_) if (kv.first == key) { kv.second = value; return; }
    items_.emplace_back(key, value);
}

void IniFile::erase_prefix(const std::string& prefix)
{
    for (size_t i = items_.size(); i-- > 0;) if (items_[i].first.compare(0, prefix.size(), prefix) == 0) items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(i));
}

// ---------------------------------------------------------------- SynthMidiOutput

namespace {
// Length of the message that starts with `status` (channel and system common messages; SysEx and real-time handled elsewhere).
size_t message_length(uint8_t status)
{
    if (status >= 0x80 && status < 0xF0) return (status >= 0xC0 && status < 0xE0) ? 2 : 3;
    switch (status) {
    case 0xF1: case 0xF3: return 2;
    case 0xF2: return 3;
    case 0xF6: case 0xF8: case 0xFA: case 0xFB: case 0xFC: case 0xFE: case 0xFF: return 1;
    default: return 0;
    }
}
} // namespace

// (thread-safety review of set_speed): close() and open() empty the event buffer, the synth's rings and the split-message
// state the sending thread writes into, so they run only while no send is inside (see the header). The loop releases a sender
// waiting for room again on every turn (it returns at once, refused as "stopped while waiting", and the player sends it again).
bool SynthMidiOutput::restart_without_senders(const std::function<bool()>& restart)
{
    restarting_.store(true);
    while (senders_.load() != 0) { release_blocked_sender(); Sleep(1); }
    const bool ok = restart();
    restarting_.store(false);
    return ok;
}

platform::OutputStatus SynthMidiOutput::send_short(uint32_t packed)
{
    platform::OutputStatus failure;   // stays the success value when try_send_short returns true
    try_send_short(packed, failure);
    return failure;
}

// The cheap success path: the same checks, delivery, counters and "refused on release" mark as send_short
// always had, but no status object is built or destroyed for a message the synth took.
bool SynthMidiOutput::try_send_short(uint32_t packed, platform::OutputStatus& failure)
{
    refused_on_release_ = false;   // describes this send only
    SendScope scope(*this);   // the synth restarts right now (restart_without_senders): received and dropped
    if (!scope.inside()) { bump(in_, 1); bump(dropped_); return true; }
    return send_short_inside(packed, failure);
}

// an array of the player's send group. While messages may wait in the group (group_ready, asked once per array and
// again after the collection was handed over) they are collected as try_send_short collects them; otherwise each goes through
// send_short_inside, and the call returns right after a message that Stop or Pause released (marked for the player, which keeps it
// and the rest). During a restart the whole array is counted received and dropped, as its messages would be one by one.
bool SynthMidiOutput::try_send_short_group(const uint32_t* packed, uint32_t count, uint32_t& processed, platform::OutputStatus& failure)
{
    refused_on_release_ = false;
    SendScope scope(*this);
    if (!scope.inside()) { bump(in_, count); bump(dropped_, count); processed = count; return true; }
    uint32_t i = 0;
    while (i < count) {
        if (is_open() && !group_held_ && in_group_ && group_ready()) {
            while (i < count) {
                const uint32_t word = packed[i];
                const uint8_t bytes[3] = { static_cast<uint8_t>(word & 0xFF), static_cast<uint8_t>((word >> 8) & 0xFF), static_cast<uint8_t>((word >> 16) & 0xFF) };
                const size_t n = message_length(bytes[0]);
                processed = ++i;
                if (n != 0 && group_.add(bytes, n)) { flush_group(); break; }
            }
            continue;
        }
        refused_on_release_ = false;
        if (!send_short_inside(packed[i], failure)) return false;
        processed = ++i;
        if (refused_on_release_) return true;
    }
    return true;
}

bool SynthMidiOutput::send_short_inside(uint32_t packed, platform::OutputStatus& failure)
{
    if (!is_open()) {
        failure = platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The integrated synthesizer is not open.");
        return false;
    }
    const uint8_t bytes[3] = { static_cast<uint8_t>(packed & 0xFF), static_cast<uint8_t>((packed >> 8) & 0xFF), static_cast<uint8_t>((packed >> 16) & 0xFF) };
    const size_t n = message_length(bytes[0]);
    if (n == 0) return true;
    // inside a send group, collected and handed over with the group (counted then). A message that may not wait
    // (live input, sound output lost, Wait mode) first hands over what was collected, so the order stays as it was sent.
    if (hold_if_group_held()) return true;
    if (in_group_ && group_ready()) {
        if (group_.add(bytes, n)) flush_group();
        return true;
    }
    if (group_.count) { flush_group(); if (group_held_) { note_refused_on_release(); return true; } }
    // A full queue is counted and shown in the statistics (nothing is dropped silently); the engine is not told, as with the
    // phone's built-in synth, because a failure here would stop playback for something the statistics already report.
    const bool delivered = deliver(bytes, n);
    // a message Stop or Pause released is counted by the event buffer as "released by Stop" only, not as
    // received and dropped: in Wait mode the player sends it again (counted then), otherwise the Stop discards it.
    if (refused_on_release_) return true;
    bump(in_, 1);
    if (!delivered) bump(dropped_);
    return true;
}

// the collected group in one step. Counted as the messages one by one were: each received, each refused one dropped.
// when the synth is no longer ready for a group (review P3-1, P3-2), one by one through deliver(), counted as
// try_send_short counts; a message Stop or Pause released is counted by the event buffer only, and it and the rest are kept
// (group_held_). A closed output takes and counts nothing, as the one-by-one path (review P3-4).
void SynthMidiOutput::flush_group(bool retry_held)
{
    const size_t count = group_.count;
    if (count == 0 || (group_held_ && !retry_held)) return;
    if (!is_open()) { group_.count = 0; group_held_ = false; return; }
    if (!group_held_ && group_handover_ready()) {
        group_.count = 0;
        const size_t accepted = deliver_group(group_.msgs, count);
        bump(in_, count);
        if (accepted < count) bump(dropped_, count - accepted);
        return;
    }
    // The flag describes the player's own current send: a message of this group refused here is kept, not sent again by the player.
    const bool refusedBefore = refused_on_release_;
    group_held_ = false;
    for (size_t i = 0; i < count; ++i) {
        refused_on_release_ = false;
        const bool delivered = deliver(group_.msgs[i].data, group_.msgs[i].length);
        if (refused_on_release_) {
            group_.keep_from(i);
            group_held_ = true;
            refused_on_release_ = refusedBefore;
            return;
        }
        bump(in_, 1);
        if (!delivered) bump(dropped_);
    }
    group_.count = 0;
    refused_on_release_ = refusedBefore;
}

// True = messages Stop or Pause released are still waiting here (tried again first): the current send must wait behind them, so
// it is refused as released too and the player sends it again later, keeping the order.
bool SynthMidiOutput::hold_if_group_held()
{
    if (!group_held_) return false;
    flush_group();
    if (!group_held_) return false;
    note_refused_on_release();
    return true;
}

platform::OutputStatus SynthMidiOutput::send_long(const output::SystemExclusiveEvent& fragment)
{
    refused_on_release_ = false;   // describes this send only
    SendScope scope(*this);   // during a restart the fragment is dropped (the assembler starts again)
    if (!scope.inside()) { assembler_.reset(); bump(in_, 1); bump(dropped_); return platform::OutputStatus::success(); }
    flush_group();                 // the messages sent before it come first
    if (group_held_) { note_refused_on_release(); return platform::OutputStatus::success(); }   // after the released ones
    if (!is_open()) return platform::OutputStatus::failure(platform::OutputErrorKind::InvalidOperation, "The integrated synthesizer is not open.");
    if (fragment.length == 0) return platform::OutputStatus::success();
    output::SystemExclusivePacket packet;
    if (assembler_.accept(fragment, packet)) {
        const bool delivered = deliver(packet.bytes.data(), packet.bytes.size());
        if (refused_on_release_) {
            // released by Stop or Pause (see send_short). The player sends this LAST fragment again, so
            // the earlier fragments of a System Exclusive message split over several events are held again.
            assembler_.restore_before_last(packet);
            return platform::OutputStatus::success();
        }
        bump(in_, 1);
        if (!delivered) bump(dropped_);
    }
    return platform::OutputStatus::success();
}

platform::OutputStatus SynthMidiOutput::reset()
{
    // handed over first, then skipped at the reset like every message before it. messages Stop
    // or Pause released are dropped with the queue (not sent).
    SendScope scope(*this);   // during a restart everything queued goes anyway; only this side is emptied
    if (!scope.inside()) { group_.count = 0; group_held_ = false; assembler_.reset(); return platform::OutputStatus::success(); }
    if (group_held_) { group_.count = 0; group_held_ = false; }
    else flush_group();
    assembler_.reset();
    if (is_open()) discard_queued();
    return platform::OutputStatus::success();
}

platform::OutputStatus SynthMidiOutput::panic()
{
    SendScope scope(*this);   // a restart stops every note; collected notes are dropped so none sounds after it
    if (!scope.inside()) { group_.count = 0; group_held_ = false; return platform::OutputStatus::success(); }
    flush_group(false);   // the notes sent before the panic come before it, so it releases them
    if (!is_open()) return platform::OutputStatus::success();
    if (deliver_panic()) {   // one marker in the event buffer: never waits, never dropped
        bump(in_, static_cast<uint64_t>(platform::kPanicMessageCount));
        return platform::OutputStatus::success();
    }
    for (int i = 0; i < platform::kPanicMessageCount; ++i) {
        const uint32_t p = platform::panic_message(i).packed;
        const uint8_t bytes[3] = { static_cast<uint8_t>(p & 0xFF), static_cast<uint8_t>((p >> 8) & 0xFF), static_cast<uint8_t>((p >> 16) & 0xFF) };
        bump(in_, 1);
        if (!deliver(bytes, 3)) bump(dropped_);
    }
    return platform::OutputStatus::success();
}

std::string format_ms(double ms)
{
    char b[32];
    std::snprintf(b, sizeof(b), ms < 10 ? "%.1f ms" : "%.0f ms", ms);
    return b;
}

std::string format_count(uint64_t n)
{
    std::string s = std::to_string(n), out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0) out += ',';
        out += s[i];
    }
    return out;
}

} // namespace synths
} // namespace midibn

// First-party unit tests (no framework). Exit code 0 when all pass.
#include "midibn/channel_index.h"
#include "midibn/event_store.h"
#include "midibn/load_progress.h"
#include "midibn/midi_loader.h"
#include "midibn/net_decimal.h"
#include "midibn/tempo_clock.h"

#include "midibn/analysis/fast_pending_queue.h"
#include "midibn/format/display_format.h"
#include "midibn/analysis/workload_analysis.h"
#include "midibn/models/model_base.h"
#include "midibn/models/queue.h"
#include "midibn/models/rate.h"
#include "midibn/routing/route_plan_view.h"
#include "midibn/sha256.h"
#include "midibn/usb_midi_packets.h"
#if MIDIBN_VECTOR_PATHS
#include "simd/note_run.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <condition_variable>
#include <memory>
#include <new>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "midibn/engine/shared_live_view.h"
#include "../tools/densest_window.h"   //

#ifdef MIDIBN_WIN98_BUILD
extern "C" int w98_cpu_family();   // w98_clock.cpp: 3 = a 386 (the player's own class 3)
extern "C" int w98_cpu_nofpu();    // w98_clock.cpp: 1 = no maths chip
#endif

bool small_memory();   // a PC with less than 64 MB (see g_small_memory)
namespace {

int g_failures = 0;
int g_checks = 0;

// P21-386FRZ5 (project decision of 12-13): on a slow processor (a 386, class 3 as the player's own self-test reads it, or no maths chip) or with MIDIBN_SELFTEST_SCALE set
// (forces it on any PC, to prove the scaled tests pass), the seven heavy tests below use 1/g_light of their files and loops; the 386 took
// 15 to 17 emulated minutes on each of the first three (P21-386FRZ3). Every check stays; counts in them are scaled to the file (sc()).
// These tests read memory only: no file or settings saves.
int g_light = 1;
const char* g_light_reason = "";
int sc(int n, int minimum = 1) { return std::max(minimum, n / g_light); }
int sc_part(int n, int parts = 4) { return g_light > 1 ? std::max(1, n / parts) : n; }   // for the tests that need more records to cross record segments (4,096 each)
int64_t parse_window_bytes() { return (int64_t(4) << 20) / g_light; }   // tracks up to a quarter of it go to the helpers; parts of at least 16 KB

void check(bool condition, const char* what)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s\n", what);
    }
}
#include "shared_live_checks.h"   // (uses check above)

std::string sha(const std::string& text)
{
    midibn::Sha256 h;
    h.update(text);
    return h.hex_digest();
}

// the Analysis's own pending queue (analysis::FastPendingQueue) must make exactly the same choices as the
// engine's models::PendingMidiQueue (the reference with the linear ranking scan), for every queue operation the
// overflow policies use, on random queues with many equal velocities, chords and shared lanes.
struct QueueTestRandom {
    uint64_t state;
    explicit QueueTestRandom(uint64_t seed) : state(seed * 2654435761ull + 88172645463325252ull) {}
    uint32_t next(uint32_t bound)
    {
        state ^= state << 13; state ^= state >> 7; state ^= state << 17;
        return static_cast<uint32_t>((state >> 11) % bound);
    }
};

void test_fast_pending_queue()
{
    using namespace midibn;
    using models::PendingMidiQueue;
    long long comparisons = 0, leastEvictions = 0, withRelease = 0;
    bool allSame = true;
    for (int mode = 0; mode < 3 && allSame; ++mode) {
        const bool noteIndex = mode != 1;
        const bool ranking = mode == 0;
        for (uint64_t seed = 1; seed <= static_cast<uint64_t>(sc(400)) && allSame; ++seed) {
            QueueTestRandom rnd(seed + 1000 * mode);
            models::EventViewList list;
            const int eventCount = 260;
            int64_t micros = 0;
            for (int i = 0; i < eventCount; ++i) {
                if (rnd.next(3) == 0) micros += 1 + rnd.next(5);
                int channel = rnd.next(4) == 0 ? 9 : static_cast<int>(rnd.next(3));
                int track = static_cast<int>(rnd.next(3));
                uint8_t key = static_cast<uint8_t>(40 + rnd.next(4));
                uint8_t velocity = static_cast<uint8_t>(1 + rnd.next(3) * 20);
                uint32_t kind = rnd.next(10);
                if (kind < 5)
                    list.events.push_back(models::EventView::create(micros, micros, track, EventKind::NoteOn, channel,
                        static_cast<uint8_t>(0x90 | channel), i, key, velocity, 3));
                else if (kind < 9)
                    list.events.push_back(models::EventView::create(micros, micros, track, EventKind::NoteOff, channel,
                        static_cast<uint8_t>(0x80 | channel), i, key, 0, 3));
                else
                    list.events.push_back(models::EventView::create(micros, micros, track, EventKind::ControlChange, channel,
                        static_cast<uint8_t>(0xB0 | channel), i, 7, 100, 3));
            }
            models::EventSource source(static_cast<const models::EventViewStore*>(&list));
            PendingMidiQueue reference(1 << 20, noteIndex);
            analysis::FastPendingQueue fast(source, noteIndex, ranking);
            std::vector<std::vector<int32_t>> unmatched(16 * 128);
            std::vector<size_t> unmatchedHead(16 * 128, 0);
            int32_t referenceCursor = 0, fastCursor = 0;
            const int capacity = 8 + static_cast<int>(rnd.next(60));
            auto same = [&]() {
                ++comparisons;
                return reference.count() == fast.count() && reference.oldest_event_index() == fast.oldest_event_index() &&
                    reference.event_indices() == fast.event_indices() && referenceCursor == fastCursor &&
                    (!noteIndex || reference.eligible_count() == fast.eligible_count());
            };
            for (int i = 0; i < eventCount && allSame; ++i) {
                // Some random removals first.
                for (int step = static_cast<int>(rnd.next(3)); step > 0 && allSame; --step) {
                    uint32_t op = rnd.next(100);
                    if (op < 8 && reference.count() > 0) {
                        allSame = reference.dequeue() == fast.dequeue();
                    }
                    else if (noteIndex && op < 20) {
                        int32_t ra = 0, rr = 0, fa = 0, fr = 0;
                        bool r = reference.try_evict_oldest_complete_note(ra, rr), f = fast.try_evict_oldest_complete_note(fa, fr);
                        allSame = r == f && ra == fa && rr == fr;
                    }
                    else if (noteIndex && op < 30) {
                        int32_t ra = 0, rr = 0, fa = 0, fr = 0;
                        bool r = reference.try_evict_oldest_complete_note_at_head(ra, rr),
                            f = fast.try_evict_oldest_complete_note_at_head(fa, fr);
                        allSame = r == f && ra == fa && rr == fr;
                    }
                    else if (noteIndex && ranking && op < 40) {
                        int32_t ra = 0, rr = 0, fa = 0, fr = 0;
                        bool r = reference.try_evict_least_important_complete_note(source, referenceCursor, ra, rr),
                            f = fast.try_evict_least_important_complete_note(fastCursor, fa, fr);
                        allSame = r == f && ra == fa && rr == fr;
                        leastEvictions += r ? 1 : 0;
                        withRelease += r && rr >= 0 ? 1 : 0;
                    }
                    else if (op >= 99) { reference.clear(); fast.clear(); }
                    if (allSame) allSame = same();
                }
                if (!allSame) break;
                while (noteIndex && ranking && reference.count() >= capacity && allSame) {
                    int32_t ra = 0, rr = 0, fa = 0, fr = 0;
                    bool r = reference.try_evict_least_important_complete_note(source, referenceCursor, ra, rr),
                        f = fast.try_evict_least_important_complete_note(fastCursor, fa, fr);
                    allSame = r == f && ra == fa && rr == fr && same();
                    leastEvictions += r ? 1 : 0;
                    withRelease += r && rr >= 0 ? 1 : 0;
                    if (!r) {   // nothing evictable (no queued attack): make room the plain way
                        allSame = reference.dequeue() == fast.dequeue() && same();
                    }
                }
                if (!(noteIndex && ranking) && reference.count() >= capacity && allSame) allSame = reference.dequeue() == fast.dequeue() && same();
                if (!allSame) break;
                // Then the event itself, paired like the complete-note tracker pairs a release with its attack.
                models::EventView view = list.at(i);
                PendingMidiQueue::Entry entry;
                entry.event_index = i;
                entry.paired_attack_index = -1;
                entry.is_note_on = view.kind == EventKind::NoteOn;
                entry.is_note_off = view.kind == EventKind::NoteOff;
                if (view.kind == EventKind::NoteOn || view.kind == EventKind::NoteOff) {
                    size_t slot = static_cast<size_t>(view.channel() * 128 + (view.data_byte(1) & 0x7F));
                    if (entry.is_note_on) unmatched[slot].push_back(i);
                    else if (unmatchedHead[slot] < unmatched[slot].size()) entry.paired_attack_index = unmatched[slot][unmatchedHead[slot]++];
                }
                if (rnd.next(12) == 0) continue;   // dropped by the policy
                reference.enqueue(entry);
                fast.enqueue(entry);
                allSame = same();
            }
        }
    }
    check(allSame, ("FastPendingQueue matches PendingMidiQueue on " + std::to_string(3 * sc(400)) +
        " random queues in three set-ups (every eviction, order, cursor)" + (g_light > 1 ? " (scaled for this processor)" : "")).c_str());
    std::printf("fast-pending-queue: %lld comparisons, %lld least-important evictions (%lld with a queued release)\n",
        comparisons, leastEvictions, withRelease);
    check(leastEvictions > 20000 * sc(400) / 400 && withRelease > 1000 * sc(400) / 400, "the random queues really exercised the least-important eviction with queued releases");
    check(comparisons > 100000 * sc(400) / 400, "the random queues were compared step by step");

    // A changed value in the Analysis window cancels the running projection: the finite-queue projection looks at the
    // cancellation request every 1024 passes of its loop (it used to look only every 16384 events).
    {
        models::EventViewList list;
        const int pairs = 60000;
        for (int i = 0; i < pairs; ++i) {
            int64_t micros = static_cast<int64_t>(i) * 10;
            uint8_t key = static_cast<uint8_t>(30 + i % 50);
            list.events.push_back(models::EventView::create(micros, micros, 0, EventKind::NoteOn, i % 3,
                static_cast<uint8_t>(0x90 | (i % 3)), 2 * i, key, static_cast<uint8_t>(1 + i % 100), 3));
            list.events.push_back(models::EventView::create(micros + 5, micros + 5, 0, EventKind::NoteOff, i % 3,
                static_cast<uint8_t>(0x80 | (i % 3)), 2 * i + 1, key, 0, 3));
        }
        analysis::AnalysisSong song;
        song.events = models::EventSource(static_cast<const models::EventViewStore*>(&list));
        song.duration_us = static_cast<int64_t>(pairs) * 10 + 10;
        auto configuration = std::make_shared<analysis::AnalysisConfiguration>();
        configuration->simulate_slowdown = true;
        configuration->service_duration_mode = models::ServiceDurationMode::ProcessingTime;
        configuration->processing_us = 200;
        configuration->queue_length_limit_enabled = true;
        configuration->queue_length_limit = 100;
        configuration->overflow_policy = models::OverflowPolicy::DropBackgroundNotes;
        long long polls = 0;
        analysis::AnalysisControl control;
        control.cancellation_requested = [&polls]() { ++polls; return false; };
        analysis::WorkloadAnalysis result = analysis::analyze_uncached(song, 100000, configuration, control);
        check(result.predicted_dropped_events > 0, "the dense test song overflows the 100-event queue");
        check(polls >= 2 * pairs / 1024 - 10, "the finite-queue projection polls for cancellation about every 1024 events");
    }
    // the file scan works out an event's time only when its tick changes. Ticks shorter than a microsecond
    // still belong to one cluster, and events on one tick to the same; the view path, which reads every event's own time,
    // must give the same figures. With tempo changes and a queue the oldest waiting event's remembered time is used too.
    {
        struct Bytes : platform::ByteSource {
            std::vector<uint8_t> data;
            int64_t size() const override { return static_cast<int64_t>(data.size()); }
            size_t read_at(int64_t offset, uint8_t* destination, size_t bytes) override
            {
                if (offset < 0 || offset >= size()) return 0;
                const size_t n = std::min(bytes, static_cast<size_t>(size() - offset));
                std::memcpy(destination, data.data() + offset, n);
                return n;
            }
        } bytes;
        std::vector<uint8_t> track;
        for (int i = 0; i < 6000; ++i) {
            if (i % 40 == 0) {   // 1 to 151 us for 960 ticks, then a slow part: 104 us a tick
                const int32_t tempo = i % 160 == 120 ? 100000 : 1 + i % 400;
                const uint8_t t[] = { 0, 0xFF, 0x51, 3, static_cast<uint8_t>(tempo >> 16), static_cast<uint8_t>(tempo >> 8), static_cast<uint8_t>(tempo) };
                track.insert(track.end(), t, t + 7);
            }
            const uint8_t n[] = { static_cast<uint8_t>(i % 3 == 0 ? 0 : i % 7), static_cast<uint8_t>(0x90 | (i / 2) % 4), static_cast<uint8_t>(40 + (i / 2) % 40), static_cast<uint8_t>(i & 1 ? 0 : 1 + i % 120) };
            track.insert(track.end(), n, n + 4);
        }
        const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
        track.insert(track.end(), end, end + 4);
        const uint8_t head[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x03, 0xC0, 'M', 'T', 'r', 'k', 0, 0, static_cast<uint8_t>(track.size() >> 8), static_cast<uint8_t>(track.size()) };
        bytes.data.assign(head, head + sizeof head);
        bytes.data.insert(bytes.data.end(), track.begin(), track.end());
        Song song;
        LoadError error;
        const bool loaded = load_song(bytes, LoadOptions(), song, error);
        check(loaded && song.store.count() == 6000, "the song of very short ticks is loaded");
        if (loaded) {
            models::EventViewList list;
            const models::EventSource compact(&song.store);
            int64_t clusters = 0;
            for (int32_t i = 0; i < compact.count(); ++i) {
                list.events.push_back(compact.at(i));
                if (i == 0 || list.events[static_cast<size_t>(i)].micros != list.events[static_cast<size_t>(i) - 1].micros) ++clusters;
            }
            for (int policy = -1; policy < 6; ++policy) {
                auto c = std::make_shared<analysis::AnalysisConfiguration>();
                c->simulate_slowdown = policy >= 0;
                c->processing_us = 30;
                c->queue_length_limit_enabled = policy >= 0;
                c->queue_length_limit = 60;
                if (policy >= 0) c->overflow_policy = static_cast<models::OverflowPolicy>(policy);
                analysis::AnalysisSong a, b;
                a.events = compact;
                b.events = models::EventSource(static_cast<const models::EventViewStore*>(&list));
                a.duration_us = b.duration_us = song.duration_us;
                const analysis::AnalysisControl control;
                const analysis::WorkloadAnalysis x = analysis::analyze_uncached(a, 1000, c, control), y = analysis::analyze_uncached(b, 1000, c, control);
                bool same = x.buckets.size() == y.buckets.size() && x.largest_timestamp_cluster == y.largest_timestamp_cluster &&
                    x.predicted_peak_queue_age_us == y.predicted_peak_queue_age_us && x.predicted_dropped_events == y.predicted_dropped_events &&
                    x.predicted_output_completion_us == y.predicted_output_completion_us;
                for (size_t i = 0; same && i < x.buckets.size(); ++i)
                    same = x.buckets[i].event_count == y.buckets[i].event_count && x.buckets[i].largest_cluster == y.buckets[i].largest_cluster &&
                        x.buckets[i].predicted_peak_queue_age_us == y.buckets[i].predicted_peak_queue_age_us;
                check(same && x.unique_timestamps == clusters && y.unique_timestamps == clusters && clusters < 4000,
                    "ticks that share a microsecond are one cluster, and the queue figures are those of the view path");
            }
        }
    }
}

// Tempo scale map (DD-180): song time -> scaled (timeline) time.
// ---- USB-MIDI packets and transfers (portable core of the private Windows direct USB output) ----
struct RecordingSink : midibn::output::UsbTransferSink {
    std::vector<std::vector<uint8_t>> transfers;
    bool fail = false;
    bool write_transfer(const uint8_t* d, size_t n) override
    {
        if (fail) return false;
        transfers.emplace_back(d, d + n);
        return true;
    }
};

bool same(const std::vector<uint8_t>& a, std::initializer_list<int> b)
{
    if (a.size() != b.size()) return false;
    size_t i = 0;
    for (int v : b) if (a[i++] != static_cast<uint8_t>(v)) return false;
    return true;
}

void test_usb_midi_packets()
{
    using namespace midibn::output;
    uint8_t p[4];
    check(usb_midi_pack_short(0, 0x7F3C90, p) && p[0] == 0x09 && p[1] == 0x90 && p[2] == 0x3C && p[3] == 0x7F, "usb note on");
    check(usb_midi_pack_short(3, 0x000040B5, p) && p[0] == 0x3B && p[1] == 0xB5 && p[2] == 0x40 && p[3] == 0, "usb control change, cable 3, data2 0 kept");
    check(usb_midi_pack_short(0, 0x7F3C80, p) && p[0] == 0x08, "usb note off cin 8");
    check(usb_midi_pack_short(0, 0x00000BC1, p) && p[0] == 0x0C && p[1] == 0xC1 && p[2] == 0x0B && p[3] == 0, "usb program change one data byte");
    check(usb_midi_pack_short(0, 0x00002DD0, p) && p[0] == 0x0D && p[2] == 0x2D && p[3] == 0, "usb channel pressure");
    check(usb_midi_pack_short(15, 0x7F4000E5, p) && p[0] == 0xFE && p[1] == 0xE5 && p[2] == 0x00 && p[3] == 0x40, "usb pitch bend, cable 15 (junk above data2 ignored)");
    check(usb_midi_pack_short(0, 0x000000F8, p) && p[0] == 0x0F && p[1] == 0xF8 && p[2] == 0 && p[3] == 0, "usb real-time clock");
    check(usb_midi_pack_short(2, 0x000000FF, p) && p[0] == 0x2F && p[1] == 0xFF, "usb real-time reset, cable 2");
    check(usb_midi_pack_short(0, 0x000010F1, p) && p[0] == 0x02 && p[2] == 0x10, "usb time code quarter frame cin 2");
    check(usb_midi_pack_short(0, 0x002010F2, p) && p[0] == 0x03 && p[2] == 0x10 && p[3] == 0x20, "usb song position cin 3");
    check(usb_midi_pack_short(0, 0x000005F3, p) && p[0] == 0x02, "usb song select cin 2");
    check(usb_midi_pack_short(0, 0x000000F6, p) && p[0] == 0x05 && p[1] == 0xF6, "usb tune request cin 5");
    check(!usb_midi_pack_short(0, 0x00003C40, p) && !usb_midi_pack_short(0, 0x000000F0, p) && !usb_midi_pack_short(0, 0x000000F7, p) &&
        !usb_midi_pack_short(0, 0x000000F4, p), "usb refuses a data byte, F0, F7, F4");

    std::vector<uint8_t> out;
    const uint8_t s2[] = {0xF0, 0xF7};
    check(usb_midi_pack_sysex(0, s2, 2, out) == 1 && same(out, {0x06, 0xF0, 0xF7, 0x00}), "sysex 2 bytes cin 6");
    out.clear();
    const uint8_t s3[] = {0xF0, 0x7E, 0xF7};
    check(usb_midi_pack_sysex(0, s3, 3, out) == 1 && same(out, {0x07, 0xF0, 0x7E, 0xF7}), "sysex 3 bytes cin 7");
    out.clear();
    const uint8_t s4[] = {0xF0, 1, 2, 0xF7};
    check(usb_midi_pack_sysex(0, s4, 4, out) == 2 && same(out, {0x04, 0xF0, 1, 2, 0x05, 0xF7, 0, 0}), "sysex 4 bytes cin 4 then 5");
    out.clear();
    const uint8_t s5[] = {0xF0, 1, 2, 3, 0xF7};
    check(usb_midi_pack_sysex(1, s5, 5, out) == 2 && same(out, {0x14, 0xF0, 1, 2, 0x16, 3, 0xF7, 0}), "sysex 5 bytes cin 4 then 6, cable 1");
    out.clear();
    const uint8_t s6[] = {0xF0, 1, 2, 3, 4, 0xF7};
    check(usb_midi_pack_sysex(0, s6, 6, out) == 2 && same(out, {0x04, 0xF0, 1, 2, 0x07, 3, 4, 0xF7}), "sysex 6 bytes cin 4 then 7");
    out.clear();
    const uint8_t s7[] = {0xF0, 1, 2, 3, 4, 5, 0xF7};
    check(usb_midi_pack_sysex(0, s7, 7, out) == 3 && same(out, {0x04, 0xF0, 1, 2, 0x04, 3, 4, 5, 0x05, 0xF7, 0, 0}), "sysex 7 bytes cin 4, 4, 5");
    check(usb_midi_sysex_packet_count(0) == 0 && usb_midi_sysex_packet_count(1) == 1 && usb_midi_sysex_packet_count(3) == 1 &&
        usb_midi_sysex_packet_count(4) == 2, "sysex packet counts");
    out.clear();
    std::vector<uint8_t> big(1000, 0x11);
    big.front() = 0xF0;
    big.back() = 0xF7;
    // 1000 bytes = 333 packets of three bytes and one packet with the last byte (CIN 5).
    check(usb_midi_pack_sysex(0, big.data(), big.size(), out) == 334 && out.size() == 334 * 4 && out[333 * 4] == 0x05 && out[0] == 0x04 &&
        out[332 * 4] == 0x04, "sysex 1000 bytes: 333 packets cin 4, the last cin 5");

    // Honest: one packet per transfer, order kept.
    {
        RecordingSink sink;
        UsbMidiBatcher b(&sink, 0, 64);
        b.begin_batch();
        for (int i = 0; i < 5; ++i) b.send_short(0x7F0090u | (static_cast<uint32_t>(60 + i) << 8));
        b.end_batch();
        check(sink.transfers.size() == 5 && b.counters().transfers_sent == 5 && b.counters().packets_sent == 5, "honest: five transfers");
        check(same(sink.transfers[0], {0x09, 0x90, 60, 0x7F}) && same(sink.transfers[4], {0x09, 0x90, 64, 0x7F}), "honest: order kept");
        check(b.packets_per_transfer() == 1 && b.counters().largest_transfer_packets == 1, "honest: one per transfer");
    }
    // Large batches of 8 in a burst of 20, then the rest at the end of the burst; outside a burst each message goes at once.
    {
        RecordingSink sink;
        UsbMidiBatcher b(&sink, 0, 64);   // 64-byte packets: limit 16
        b.set_mode(UsbSendKind::LargeBatches, 8);
        check(b.limit() == 16 && b.packets_per_transfer() == 8, "large: limit 16, N 8");
        b.begin_batch();
        for (int i = 0; i < 20; ++i) b.send_short(0x7F0090u | (static_cast<uint32_t>(i) << 8));
        check(sink.transfers.size() == 2 && b.waiting_packets() == 4, "large: two full transfers, four waiting");
        b.end_batch();
        check(sink.transfers.size() == 3 && sink.transfers[0].size() == 32 && sink.transfers[2].size() == 16 && b.waiting_packets() == 0,
            "large: 8, 8 and 4 packets");
        check(sink.transfers[1][1 * 4 + 2] == 9 && sink.transfers[2][3 * 4 + 2] == 19, "large: order kept across transfers");
        b.send_short(0x7F0080);
        check(sink.transfers.size() == 4 && sink.transfers[3].size() == 4, "large: a message outside a burst goes at once");
        check(b.counters().packets_sent == 21 && b.counters().transfers_sent == 4 && b.counters().largest_transfer_packets == 8 &&
            b.counters().messages == 21, "large: counters");
        b.set_mode(UsbSendKind::LargeBatches, 63);
        check(b.packets_per_transfer() == 16, "large: N cut to the endpoint limit");
        UsbMidiBatcher cheap(&sink, 0, 32);
        cheap.set_mode(UsbSendKind::LargeBatches, 63);
        check(cheap.limit() == 8 && cheap.packets_per_transfer() == 8, "large: 32-byte endpoint takes 8");
        UsbMidiBatcher fast(&sink, 0, 512);
        fast.set_mode(UsbSendKind::LargeBatches, 500);
        check(fast.limit() == 128 && fast.packets_per_transfer() == 128, "large: high speed takes up to 128");
        b.set_mode(UsbSendKind::Honest, 8);
        check(b.packets_per_transfer() == 1, "honest overrides N");
    }
    // SysEx joins the stream in order; real-time bytes are packets like any other; a failing sink is counted, not hidden.
    {
        RecordingSink sink;
        UsbMidiBatcher b(&sink, 1, 64);
        b.set_mode(UsbSendKind::LargeBatches, 4);
        b.begin_batch();
        b.send_short(0x7F3C90);
        b.send_sysex(s5, 5);
        b.send_short(0x0000F8);
        b.end_batch();
        check(sink.transfers.size() == 1 && same(sink.transfers[0], {0x19, 0x90, 0x3C, 0x7F, 0x14, 0xF0, 1, 2, 0x16, 3, 0xF7, 0, 0x1F, 0xF8, 0, 0}),
            "mixed: note, sysex (two packets), real-time, all cable 1, one transfer");
        sink.fail = true;
        const bool ok = b.send_short(0x7F3C90);
        check(!ok && b.counters().transfers_failed == 1 && b.counters().packets_failed == 1, "failure counted");
        sink.fail = false;
        b.begin_batch();
        b.send_short(0x7F3C90);
        b.discard();
        b.end_batch();
        check(b.waiting_packets() == 0 && b.counters().packets_failed == 2, "discard counted as failed");
        check(!b.send_short(0x00003C) && b.counters().rejected_messages == 1, "bad status rejected and counted");
    }
}

void test_time_map()
{
    using midibn::models::TimeMap;
    TimeMap map;
    check(!map.active() && map.percent() == 100, "a new map is the identity and inactive");
    check(map.to_timeline(123456789) == 123456789 && map.to_song(123456789) == 123456789, "100 % is exactly the identity");
    map.reset(200);
    check(map.active() && map.percent() == 200, "200 % is active");
    check(map.to_timeline(1000000) == 500000 && map.to_song(500000) == 1000000, "200 %: half the time, both ways");
    check(map.to_timeline(3) == 2 && map.to_timeline(1) == 1 && map.to_timeline(2) == 1, "rounded half up (3/2 -> 2, 1/2 -> 1)");
    map.reset(10);
    check(map.to_timeline(1000000) == 10000000 && map.to_song(10000000) == 1000000, "10 %: ten times as long");
    map.reset(400);
    check(map.to_timeline(1000000) == 250000 && map.to_song(250000) == 1000000, "400 %: a quarter of the time");
    map.reset(100);
    check(!map.active(), "reset to 100 % is inactive again");
    // a very long song does not overflow: 10 hours at 10 %
    map.reset(10);
    const int64_t tenHours = 36000LL * 1000000;
    check(map.to_timeline(tenHours) == tenHours * 10, "ten hours at 10 % is exact");

    // appending a segment: continuous at the join, later times follow the new scale, earlier ones are unchanged
    map.reset(100);
    check(map.append_at_timeline(305000, 200), "a segment is appended");
    check(map.active() && map.percent() == 200, "now 200 %");
    check(map.to_timeline(305000) == 305000 && map.to_timeline(0) == 0 && map.to_timeline(300000) == 300000, "before the join: unchanged");
    check(map.to_timeline(505000) == 405000, "after the join: half speed from there");
    check(map.to_song(405000) == 505000 && map.to_song(305000) == 305000 && map.to_song(100) == 100, "inverse on both sides of the join");
    check(map.append_at_timeline(405000, 50), "a second segment");
    check(map.to_timeline(505000) == 405000 && map.to_timeline(605000) == 405000 + 200000, "third piece at 50 %: twice as long");
    // monotone over a dense sweep with many changes, and the inverse is within a microsecond
    TimeMap many;
    int64_t t = 0;
    const int percents[] = { 400, 10, 137, 100, 250, 33, 399, 11 };
    for (int i = 0; i < 400; ++i) {
        t += 1000 + (i * 37) % 5000;
        check(many.append_at_timeline(t, percents[i % 8]), "append in a long run");
    }
    bool monotone = true, inverse = true;
    int64_t previous = -1;
    for (int64_t s = 0; s < 3000000; s += 997) {
        int64_t timeline = many.to_timeline(s);
        if (timeline < previous) monotone = false;
        previous = timeline;
        int64_t back = many.to_song(timeline);
        int64_t slack = 10;   // at 10 % one timeline microsecond is ten song microseconds
        if (back > s + slack || back < s - slack) inverse = false;
    }
    check(monotone, "the map never runs backwards over 400 changes");
    check(inverse, "the inverse returns to the song time within the rounding");
    // full: appending stops cleanly
    TimeMap full;
    bool refused = false;
    for (int i = 0; i < TimeMap::kCapacity + 5; ++i)
        if (!full.append_at_timeline(1000 + i, 150 + (i % 2))) { refused = true; break; }
    check(refused, "a full map refuses a new segment");
    check(full.to_timeline(5000) >= 0, "a full map still answers");
}

// ------------------------------------------------------------ parallel track parsing (prompt 019)

class MemoryByteSource : public midibn::platform::ByteSource {
public:
    explicit MemoryByteSource(const std::vector<uint8_t>& bytes) : bytes_(bytes) {}
    int64_t size() const override { return static_cast<int64_t>(bytes_.size()); }
    size_t read_at(int64_t offset, uint8_t* buffer, size_t count) override
    {
        if (offset < 0 || offset >= size()) return 0;
        const size_t n = std::min(count, static_cast<size_t>(size() - offset));
        std::memcpy(buffer, bytes_.data() + offset, n);
        return n;
    }

private:
    const std::vector<uint8_t>& bytes_;
};

// A thread starter as the platform layers provide it (only start_thread and usable_processors are used by the loader).
class TestThreads : public midibn::platform::EngineServices {
public:
    // refuseAfter >= 0: the system refuses every thread after that many (as when it runs out of resources).
    explicit TestThreads(uint32_t usable, int refuseAfter = -1) : usable_(usable), refuse_after_(refuseAfter) {}
    std::atomic<int> started{ 0 };
    std::atomic<int> refused{ 0 };
    midibn::platform::Clock& clock() override { return clock_; }
    std::unique_ptr<midibn::platform::WakeEvent> create_wake_event(midibn::platform::WakeEventRole, bool, bool) override
    {
        return nullptr;
    }
    std::unique_ptr<midibn::platform::Waiter> create_waiter(midibn::platform::WakeEvent&, midibn::platform::PlatformError&) override
    {
        return nullptr;
    }
    std::unique_ptr<midibn::platform::Thread> start_thread(std::function<void()> body, midibn::platform::ThreadPriority,
        const char*, midibn::platform::PlatformError& error) override
    {
        if (refuse_after_ >= 0 && started.load() >= refuse_after_) {
            ++refused;
            error.type = "Win32Exception";
            error.message = "Not enough resources (test).";
            return nullptr;
        }
        ++started;
        return std::unique_ptr<midibn::platform::Thread>(new StdThread(std::move(body)));
    }
    uint32_t usable_processors() const override { return usable_; }

private:
    struct NoClock : midibn::platform::Clock {
        int64_t now_ticks() const override { return 0; }
        int64_t frequency() const override { return 1; }
    };
    class StdThread : public midibn::platform::Thread {
    public:
        explicit StdThread(std::function<void()> body) : thread_([body]() { body(); }) {}
        ~StdThread() override { if (thread_.joinable()) thread_.join(); }
        void join() override { if (thread_.joinable()) thread_.join(); }
        bool join(int32_t) override { join(); return true; }
        bool is_alive() const override { return thread_.joinable(); }
        bool is_current() const override { return thread_.get_id() == std::this_thread::get_id(); }
        void detach() override { if (thread_.joinable()) thread_.detach(); }

    private:
        std::thread thread_;
    };
    NoClock clock_;
    uint32_t usable_;
    int refuse_after_;
};

// Records every monitor call in order; asks to cancel at the given cancellation check (0 = never).
class RecordingMonitor : public midibn::LoadMonitor {
public:
    explicit RecordingMonitor(int cancelAtCheck = 0) : cancel_at_(cancelAtCheck) {}
    std::vector<std::string> calls;
    void progress(const midibn::LoadProgress& p) override
    {
        calls.push_back(p.stage + " " + std::to_string(p.completed_tracks) + "/" + std::to_string(p.total_tracks) + " " +
            std::to_string(p.overall_completed) + "/" + std::to_string(p.overall_total) + " " +
            std::to_string(p.stage_completed) + "/" + std::to_string(p.stage_total));
    }
    bool cancellation_requested() override
    {
        calls.push_back("check");
        return cancel_at_ > 0 && ++checks_ >= cancel_at_;
    }

private:
    int cancel_at_;
    int checks_ = 0;
};

void put32(std::vector<uint8_t>& out, uint32_t v)
{
    for (int s = 24; s >= 0; s -= 8) out.push_back(static_cast<uint8_t>(v >> s));
}

// Format 1, `tracks` tracks of `notes` note on/off pairs each (a few hundred KB per track: several reader refills).
std::vector<uint8_t> parallel_test_file(int tracks, int notes)
{
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1 };
    f.push_back(static_cast<uint8_t>(tracks >> 8)); f.push_back(static_cast<uint8_t>(tracks));
    f.push_back(0x01); f.push_back(0xE0);
    for (int t = 0; t < tracks; ++t) {
        std::vector<uint8_t> b;
        if (t == 0) { const uint8_t tempo[] = { 0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20 }; b.insert(b.end(), tempo, tempo + 7); }
        const uint8_t ch = static_cast<uint8_t>(t % 16);
        for (int i = 0; i < notes; ++i) {
            const uint8_t key = static_cast<uint8_t>(36 + (i + t) % 48);
            b.push_back(static_cast<uint8_t>(1 + (i % 3))); b.push_back(0x90 | ch); b.push_back(key); b.push_back(100);
            b.push_back(1); b.push_back(0x80 | ch); b.push_back(key); b.push_back(0);
            if (t == 1 && i == 7) { const uint8_t sx[] = { 0, 0xF0, 3, 0x7E, 0x09, 0xF7 }; b.insert(b.end(), sx, sx + 6); }
        }
        const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
        b.insert(b.end(), end, end + 4);
        f.push_back('M'); f.push_back('T'); f.push_back('r'); f.push_back('k');
        put32(f, static_cast<uint32_t>(b.size()));
        f.insert(f.end(), b.begin(), b.end());
    }
    return f;
}

struct ParallelRun {
    bool ok = false;
    midibn::LoadError error;
    std::unique_ptr<midibn::Song> song;
    std::vector<std::string> calls;
    midibn::SplitStatistics split;
};

ParallelRun parallel_load(const std::vector<uint8_t>& file, midibn::platform::EngineServices* threads, int parseThreads,
    int cancelAtCheck)
{
    ParallelRun run;
    MemoryByteSource source(file);
    RecordingMonitor monitor(cancelAtCheck);
    midibn::LoadOptions options;
    options.monitor = &monitor;
    options.collect_tempo_map = true;
    options.threads = threads;
    options.parse_threads = parseThreads;
    options.parse_window_bytes = parse_window_bytes();   // tracks up to 1 MiB go to the helpers (P21-386FRZ5: 1/g_light of it on a slow processor)
    options.split_statistics = &run.split;
    options.merge_wave_events = -1;   // only the parse helpers start (the merge has no minimum size since DD-567)
    run.song.reset(new midibn::Song());
    run.ok = midibn::load_song(source, options, *run.song, run.error);
    run.calls = monitor.calls;
    return run;
}

bool same_song(const midibn::Song& a, const midibn::Song& b)
{
    if (a.store.count() != b.store.count() || a.note_count != b.note_count || a.duration_us != b.duration_us ||
        a.tempo_map.size() != b.tempo_map.size() ||
        a.store.records.long_event_count() != b.store.records.long_event_count() ||
        a.store.payloads.length() != b.store.payloads.length())
        return false;
    for (int64_t i = 0; i < a.store.count(); ++i) {
        const midibn::RecordMessage& x = a.store.records.message_at(i);
        const midibn::RecordMessage& y = b.store.records.message_at(i);
        if (a.store.records.tick_at(i) != b.store.records.tick_at(i) || a.store.records.micros_at(i) != b.store.records.micros_at(i) ||
            x.track != y.track || x.metadata != y.metadata) return false;
        if (!x.is_long()) {
            if (x.packed != y.packed) return false;
            continue;
        }
        int64_t xo, yo;
        int32_t xl, yl;
        a.store.records.long_extent(x, xo, xl);
        b.store.records.long_extent(y, yo, yl);
        if (xl != yl || xo != yo) return false;
        for (int32_t k = 0; k < xl; ++k)
            if (a.store.payloads.at(xo + k) != b.store.payloads.at(yo + k)) return false;
    }
    return true;
}

void check(bool ok, const std::string& message) { check(ok, message.c_str()); }

// Format 0, one long track: running status, metas (tempo, names), short and long SysEx, a repair after
// a meta; `damageAt` > 0 puts a data byte of 0x90 inside the note `damageAt`.
std::vector<uint8_t> long_track_file(int notes, int damageAt)
{
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xE0 };
    std::vector<uint8_t> b;
    for (int i = 0; i < notes; ++i) {
        const uint8_t key = static_cast<uint8_t>(36 + i % 48);
        if (i % 997 == 0) { const uint8_t t[] = { 0, 0xFF, 0x51, 3, 0x07, static_cast<uint8_t>(i), 0x20 }; b.insert(b.end(), t, t + 7); }
        if (i % 5003 == 0) {
            const uint8_t n[] = { 0, 0xFF, 0x03, 5, 'P', 'a', 'r', 't', static_cast<uint8_t>('0' + i % 10) };
            b.insert(b.end(), n, n + 9);
            if (i > 0) { b.push_back(0); b.push_back(key); b.push_back(1); }   // data after a meta: repaired with the last channel status
        }
        if (i % 7919 == 0) {
            b.push_back(0); b.push_back(0xF0); b.push_back(40);
            for (int k = 0; k < 39; ++k) b.push_back(static_cast<uint8_t>((k + i) & 0x7F));
            b.push_back(0xF7);
            const uint8_t sx[] = { 0, 0xF0, 2, 0x7E, 0xF7 };
            b.insert(b.end(), sx, sx + 5);
        }
        if (i % 3001 == 0) { const uint8_t s[] = { 0, 0xF8 }; b.insert(b.end(), s, s + 2); }
        b.push_back(static_cast<uint8_t>(i % 5)); b.push_back(0x90); b.push_back(key);
        b.push_back(damageAt > 0 && i == damageAt ? 0x90 : 100);
        if (i % 300 == 0) { b.push_back(0x81); b.push_back(0x00); } else b.push_back(1);   // a two-byte delta now and then
        b.push_back(key); b.push_back(0);   // running status: note-on with velocity 0
    }
    const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
    b.insert(b.end(), end, end + 4);
    f.push_back('M'); f.push_back('T'); f.push_back('r'); f.push_back('k');
    put32(f, static_cast<uint32_t>(b.size()));
    f.insert(f.end(), b.begin(), b.end());
    return f;
}

void test_split_long_track()
{
    // About 2.4 MB in one track; the test window (4 MiB) gives 64 KB parts, so about 35 of them.
    // P21-386FRZ5, scaled: 1/g_light of the notes and of the window (parts of at least 16 KB: fewer of them, so the part count asked for is lower).
    const int notes = sc(250000);
    const int minParts = g_light > 1 ? 4 : 20;
    const std::vector<uint8_t> file = long_track_file(notes, 0);
    const ParallelRun one = parallel_load(file, nullptr, 0, 0);
    check(one.ok && one.song->store.count() > 2 * notes && one.split.tracks == 0, "split track: the one-thread load succeeds");
    for (int threads : { 1, 2, 8 }) {
        TestThreads pool(8);
        const ParallelRun par = parallel_load(file, &pool, threads, 0);
        const std::string n = std::to_string(threads);
        check(threads == 1 || pool.started.load() > 0, "split track: helpers started at " + n + " threads");
        check(par.ok && same_song(*one.song, *par.song) && par.song->tempo_map.size() == one.song->tempo_map.size(),
            "split track: the song is identical at " + n + " threads");
        check(par.calls == one.calls, "split track: progress reports and checks identical at " + n + " threads");
        check(threads == 1 ? par.split.tracks == 0 : (par.split.tracks == 1 && par.split.parts >= minParts && par.split.rest_here == 0),
            "split track: the track was parsed in parts at " + n + " threads");
    }
    for (int at : { 1, 3, 40, 200 }) {   // Cancel at different checks: the same calls, then the same cancellation
        TestThreads pool(8);
        const ParallelRun base = parallel_load(file, nullptr, 0, at);
        const ParallelRun par = parallel_load(file, &pool, 8, at);
        check(par.ok == base.ok && par.error.type == base.error.type && par.calls == base.calls,
            "split track: Cancel at check " + std::to_string(at) + " behaves as on one thread");
        check(at < 40 || par.split.parts > 0, "split track: Cancel at check " + std::to_string(at) + " came during the split");
    }
    for (int damage : { 5, sc(120000), notes - 10 }) {   // damage: the same error and the same repaired song
        const std::vector<uint8_t> bad = long_track_file(notes, damage);
        TestThreads pool(8);
        const ParallelRun base = parallel_load(bad, nullptr, 0, 0);
        const ParallelRun par = parallel_load(bad, &pool, 8, 0);
        check(base.ok == par.ok && par.error.message == base.error.message && par.calls == base.calls &&
            (!base.ok || same_song(*base.song, *par.song)),
            "split track: damage at note " + std::to_string(damage) + " gives the one-thread result");
        check(damage < 1000 || (par.split.parts > 0 && par.split.rest_here == 1),
            "split track: parts before the damage at note " + std::to_string(damage) + ", the rest on the loading thread");
    }
}

void test_parallel_parse()
{
    const int notes = sc(40000);   // P21-386FRZ5: 1/g_light of the notes on a slow processor
    const std::vector<uint8_t> file = parallel_test_file(6, notes);   // 6 tracks of about 320 KB
    const ParallelRun one = parallel_load(file, nullptr, 0, 0);
    check(one.ok && one.song->store.count() > 6 * 2 * notes, "parallel parse: the one-thread load succeeds");

    TestThreads three(8);
    const ParallelRun par = parallel_load(file, &three, 3, 0);
    check(three.started.load() == 3, "parallel parse: three helpers started through the thread starter");
    check(par.ok && same_song(*one.song, *par.song), "parallel parse: the song is identical to the one-thread load");
    check(par.calls == one.calls, "parallel parse: progress reports and cancellation checks identical and in order");

    TestThreads automatic(4);
    const ParallelRun autoRun = parallel_load(file, &automatic, 0, 0);
    check(automatic.started.load() == 4, "parallel parse: automatic = one helper per usable processor");
    check(autoRun.ok && same_song(*one.song, *autoRun.song), "parallel parse: automatic gives the same song");

    TestThreads single(1);   // one usable processor (the few-processor case): no helper
    const ParallelRun singleRun = parallel_load(file, &single, 0, 0);
    check(single.started.load() == 0, "parallel parse: one usable processor starts no helper");
    check(singleRun.ok && singleRun.calls == one.calls, "parallel parse: one usable processor loads as before");

    const ParallelRun none = parallel_load(file, nullptr, 3, 0);
    check(none.ok && none.calls == one.calls, "parallel parse: without a thread starter every track is parsed here");

    for (int at : { 1, 2, 5, 9, 14 }) {
        const ParallelRun c1 = parallel_load(file, nullptr, 0, at);
        TestThreads t(8);
        const ParallelRun cp = parallel_load(file, &t, 3, at);
        check(!c1.ok && midibn::is_cancellation(c1.error), "parallel parse: one-thread load cancelled");
        check(!cp.ok && midibn::is_cancellation(cp.error) && cp.error.message == c1.error.message,
            "parallel parse: parallel load cancelled with the same message");
        check(cp.calls == c1.calls, "parallel parse: the same calls up to the cancellation");
    }
}

bool same_series(const midibn::IndexSeries& a, const midibn::IndexSeries& b)
{
    if (a.count() != b.count()) return false;
    for (int32_t i = 0; i < a.count(); ++i)
        if (a[i].event_index != b[i].event_index || a[i].value != b[i].value) return false;
    return true;
}

// Every entry of both indexes (the source values and the chase state) is the same.
bool same_indexes(const midibn::Song& a, const midibn::Song& b)
{
    if (a.source_index.entry_count() != b.source_index.entry_count() ||
        a.chase_index.entry_count() != b.chase_index.entry_count() ||
        a.chase_index.parameter_series_count() != b.chase_index.parameter_series_count())
        return false;
    for (int s = 0; s < midibn::SourceValueIndex::kSlotCount; ++s)
        if (!same_series(a.source_index.slot(s), b.source_index.slot(s))) return false;
    for (int c = 0; c < 16; ++c) {
        for (int s = 0; s < midibn::ChaseIndex::kSlotsPerChannel; ++s)
            if (!same_series(a.chase_index.state(c, s), b.chase_index.state(c, s))) return false;
        if (!same_series(a.chase_index.resets(c), b.chase_index.resets(c)) ||
            !same_series(a.chase_index.selectors(c), b.chase_index.selectors(c)) ||
            a.chase_index.parameters(c).size() != b.chase_index.parameters(c).size())
            return false;
        for (size_t p = 0; p < a.chase_index.parameters(c).size(); ++p)
            if (a.chase_index.parameters(c)[p].key != b.chase_index.parameters(c)[p].key ||
                !same_series(a.chase_index.parameters(c)[p].values, b.chase_index.parameters(c)[p].values))
                return false;
    }
    return true;
}

// Format 1 for the parallel merge: `tracks` tracks (track 3 empty) whose events interleave unevenly, many on shared
// ticks, with controllers, programs, pitch bends, (N)RPN selections and data entry for the indexes, tempo changes all
// through the song (track 0), long SysEx messages near the start, in the middle and at the end, and a short one.
std::vector<uint8_t> merge_test_file(int tracks, int events)
{
    std::vector<uint8_t> f = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1 };
    f.push_back(static_cast<uint8_t>(tracks >> 8)); f.push_back(static_cast<uint8_t>(tracks));
    f.push_back(0x00); f.push_back(0x60);
    for (int t = 0; t < tracks; ++t) {
        std::vector<uint8_t> b;
        const uint8_t ch = static_cast<uint8_t>(t % 16);
        const int count = t == 3 ? 0 : events + (t * 37) % 500;
        for (int i = 0; i < count; ++i) {
            // Deltas 0 to 3 ticks, with long runs of 0 (many events on one tick) in some tracks.
            const uint8_t delta = static_cast<uint8_t>((i % 11 < 6 && t % 2 == 0) ? 0 : (i + t) % 4);
            b.push_back(delta);
            switch ((i * 7 + t) % 13) {
            case 0: b.push_back(0xB0 | ch); b.push_back(static_cast<uint8_t>(7 + (i % 5))); b.push_back(static_cast<uint8_t>(i % 128)); break;
            case 1: b.push_back(0xE0 | ch); b.push_back(static_cast<uint8_t>(i % 128)); b.push_back(static_cast<uint8_t>((i / 3) % 128)); break;
            case 2: b.push_back(0xC0 | ch); b.push_back(static_cast<uint8_t>(i % 128)); break;
            case 3: b.push_back(0xB0 | ch); b.push_back(static_cast<uint8_t>(i % 2 ? 101 : 99)); b.push_back(static_cast<uint8_t>(i % 3)); break;
            case 4: b.push_back(0xB0 | ch); b.push_back(6); b.push_back(static_cast<uint8_t>(i % 100)); break;
            case 5: b.push_back(0xD0 | ch); b.push_back(static_cast<uint8_t>(i % 128)); break;
            default: {
                const uint8_t key = static_cast<uint8_t>(30 + (i + t) % 60);
                b.push_back(static_cast<uint8_t>(((i & 1) ? 0x80 : 0x90) | ch)); b.push_back(key); b.push_back((i & 1) ? 0 : 90);
            }
            }
            if (t == 0 && i % 997 == 500) {   // tempo change
                const uint8_t tempo[] = { 0, 0xFF, 0x51, 3, 0x05, static_cast<uint8_t>(i % 256), 0x20 };
                b.insert(b.end(), tempo, tempo + 7);
            }
            if (t == 2 && (i == 5 || i == count / 2 || i == count - 2)) {   // long SysEx (6 bytes)
                const uint8_t sx[] = { 0, 0xF0, 5, 0x41, 0x10, 0x42, 0x12, 0xF7 };
                b.insert(b.end(), sx, sx + 8);
            }
            if (t == 4 && i == count / 3) {   // short SysEx (kept in the record)
                const uint8_t sx[] = { 0, 0xF0, 2, 0x7E, 0xF7 };
                b.insert(b.end(), sx, sx + 5);
            }
        }
        const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
        b.insert(b.end(), end, end + 4);
        f.push_back('M'); f.push_back('T'); f.push_back('r'); f.push_back('k');
        put32(f, static_cast<uint32_t>(b.size()));
        f.insert(f.end(), b.begin(), b.end());
    }
    return f;
}

ParallelRun merge_load(const std::vector<uint8_t>& file, midibn::platform::EngineServices* threads, int parseThreads,
    int64_t waveEvents, int cancelAtCheck, midibn::MergeStatistics* statistics = nullptr, int faultRange = -1)
{
    ParallelRun run;
    MemoryByteSource source(file);
    RecordingMonitor monitor(cancelAtCheck);
    midibn::LoadOptions options;
    options.monitor = &monitor;
    options.collect_tempo_map = true;
    options.threads = threads;
    options.parse_threads = parseThreads;
    options.merge_wave_events = waveEvents;
    options.merge_statistics = statistics;
    options.merge_fault_range = faultRange;
    run.song.reset(new midibn::Song());
    run.ok = midibn::load_song(source, options, *run.song, run.error);
    run.calls = monitor.calls;
    return run;
}

void test_parallel_merge()
{
    const std::vector<uint8_t> file = merge_test_file(19, sc_part(9000, 8));   // about 170,000 events (P21-386FRZ5: an eighth of them on a slow processor)
    const ParallelRun one = merge_load(file, nullptr, 0, 0, 0);
    check(one.ok && one.song->store.count() > 18 * sc_part(9000, 8) && one.song->store.records.long_event_count() == 3,
        "parallel merge: the one-thread load succeeds");
    // Wave sizes from a few events (ranges of one tick or inside one; many waves with exact range ends) to bigger
    // than the song (one wave).
    int64_t released = 0;
    for (int64_t wave : { int64_t(50), int64_t(1000), int64_t(33333), int64_t(1000000) }) {
        for (int threads : { 2, 3, 8 }) {
            TestThreads starter(8);
            midibn::MergeStatistics stats;
            const ParallelRun par = merge_load(file, &starter, threads, wave, 0, &stats);
            const std::string what = " (waves of " + std::to_string(wave) + ", " + std::to_string(threads) + " threads)";
            check(starter.started.load() == threads + threads - 1,
                ("parallel merge: parse helpers and merge helpers started through the starter" + what).c_str());
            check(par.ok && same_song(*one.song, *par.song), ("parallel merge: the song is identical" + what).c_str());
            check(par.ok && same_indexes(*one.song, *par.song), ("parallel merge: the indexes are identical" + what).c_str());
            check(par.calls == one.calls, ("parallel merge: progress reports and cancellation checks identical" + what).c_str());
            // Every wave really merged by the threads, the long SysEx messages included (none merged again).
            check(stats.workers == threads && stats.waves > 0 && stats.redone_waves == 0 && stats.partly_redone_waves == 0 &&
                stats.long_events == 3, ("parallel merge: every wave merged by the threads" + what).c_str());
            released += stats.released_segments;
        }
    }
    if (g_light > 1 && released == 0) {   // P21-386FRZ5: the eighth-size song is too small to free a whole segment: one load of a quarter-size song (several 4,096-record segments) does
        const std::vector<uint8_t> bigger = merge_test_file(19, sc_part(9000, 4));
        TestThreads starter(8);
        midibn::MergeStatistics stats;
        const ParallelRun par = merge_load(bigger, &starter, 3, 1000, 0, &stats);
        check(par.ok, "parallel merge: the quarter-size song loads");
        released += stats.released_segments;
    }
    check(released > 0, "parallel merge: unused record segments are freed at the end");
    {   // automatic thread count; -1 = the one-thread merge even with helpers
        TestThreads automatic(4);
        const ParallelRun autoRun = merge_load(file, &automatic, 0, 5000, 0);
        check(automatic.started.load() == 4 + 3, "parallel merge: automatic = one thread per usable processor (3 helpers)");
        check(autoRun.ok && same_song(*one.song, *autoRun.song) && same_indexes(*one.song, *autoRun.song) &&
            autoRun.calls == one.calls, "parallel merge: automatic gives the same song");
        TestThreads off(4);
        const ParallelRun offRun = merge_load(file, &off, 0, -1, 0);
        check(off.started.load() == 4 && offRun.ok && offRun.calls == one.calls,
            "parallel merge: -1 merges on the loading thread (only the parse helpers start)");
        TestThreads small(4);
        const ParallelRun smallRun = merge_load(file, &small, 0, 0, 0);
        check(small.started.load() > 4 && smallRun.ok && same_song(*one.song, *smallRun.song) && smallRun.calls == one.calls,
            "parallel merge: automatic merges a small song on several threads too (DD-567: no minimum size)");
    }
    {   // a "wall": half of every track's events on one tick, the rest one tick apart (range ends inside a tick)
        const int wallEvents = sc_part(6000, 8);   // P21-386FRZ5
        const int64_t bigWave = 12 * wallEvents / 18;   // 2000 for the full-size wall
        std::vector<uint8_t> wall = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 12, 0x01, 0xE0 };
        for (int t = 0; t < 12; ++t) {
            std::vector<uint8_t> b;
            for (int i = 0; i < wallEvents; ++i) {
                b.push_back(i < wallEvents / 2 || (i % 2) == 0 ? 0 : 1);
                b.push_back(static_cast<uint8_t>(0x90 | (t % 16))); b.push_back(static_cast<uint8_t>(40 + i % 40));
                b.push_back(static_cast<uint8_t>(i % 2 ? 0 : 64));
            }
            const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
            b.insert(b.end(), end, end + 4);
            wall.push_back('M'); wall.push_back('T'); wall.push_back('r'); wall.push_back('k');
            put32(wall, static_cast<uint32_t>(b.size()));
            wall.insert(wall.end(), b.begin(), b.end());
        }
        const ParallelRun w1 = merge_load(wall, nullptr, 0, 0, 0);
        for (int64_t wave : { int64_t(100), bigWave }) {
            TestThreads starter(8);
            midibn::MergeStatistics stats;
            const ParallelRun wp = merge_load(wall, &starter, 5, wave, 0, &stats);
            check(w1.ok && wp.ok && same_song(*w1.song, *wp.song) && same_indexes(*w1.song, *wp.song) && wp.calls == w1.calls,
                ("parallel merge: a song with " + std::to_string(12 * wallEvents) + " events on one tick is identical").c_str());
            // Review P2-1: only the waves inside the wall need their range ends found exactly; the waves after it are
            // planned from where the last one really ended (before the fix every later wave was refined too), and
            // the twelve alike tracks no longer put their samples on the same ticks. (Waves of 100 are smaller than
            // the planning's resolution, 256 events per track sample, so most of them are refined either way.)
            check(wave < bigWave || (stats.refined_waves > 0 && stats.refined_waves <= 12 * wallEvents / wave + 2),
                ("parallel merge: after the wall the waves are planned again (refined " +
                 std::to_string(stats.refined_waves) + ", waves of " + std::to_string(wave) + ")").c_str());
        }
    }
    {   // a file without long SysEx: every wave merged by the threads
        const std::vector<uint8_t> plain = parallel_test_file(5, sc(30000));
        const ParallelRun p1 = merge_load(plain, nullptr, 0, 0, 0);
        TestThreads starter(8);
        const ParallelRun pp = merge_load(plain, &starter, 4, 4096, 0);
        check(p1.ok && pp.ok && same_song(*p1.song, *pp.song) && same_indexes(*p1.song, *pp.song) && pp.calls == p1.calls,
            "parallel merge: a plain song is identical");
    }
    {   // short tracks spread over the song, waves planned by the loader: few waves, their range ends found by
        // the estimate (before, 120 of 193 waves had them found exactly, at 12 times the one-thread merge's work)
        const int trackCount = 250, trackEvents = 160;
        std::vector<uint8_t> many = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 250, 0x01, 0xE0 };
        uint32_t random = 1;
        for (int t = 0; t < trackCount; ++t) {
            std::vector<uint8_t> b;
            for (int i = 0; i < trackEvents; ++i) {
                random = random * 1103515245u + 12345u;
                b.push_back(static_cast<uint8_t>((random >> 16) % 100));
                b.push_back(static_cast<uint8_t>(0x90 | (t % 16))); b.push_back(static_cast<uint8_t>(40 + i % 40)); b.push_back(static_cast<uint8_t>(i % 2 ? 0 : 64));
            }
            const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
            b.insert(b.end(), end, end + 4);
            many.push_back('M'); many.push_back('T'); many.push_back('r'); many.push_back('k');
            put32(many, static_cast<uint32_t>(b.size()));
            many.insert(many.end(), b.begin(), b.end());
        }
        const ParallelRun m1 = merge_load(many, nullptr, 0, 0, 0);
        TestThreads starter(8);
        midibn::MergeStatistics stats;
        const ParallelRun mp = merge_load(many, &starter, 4, 0, 0, &stats);
        check(m1.ok && mp.ok && same_song(*m1.song, *mp.song) && mp.calls == m1.calls, "parallel merge: 250 short tracks are identical");
        check(stats.workers == 4 && stats.waves >= 2 && stats.waves <= 4 && stats.refined_waves == 0,
            ("parallel merge: 250 short tracks take few waves, none planned twice (" + std::to_string(stats.waves) + ", " +
             std::to_string(stats.refined_waves) + ")").c_str());
    }
    if (g_light <= 1) {   // ticks too large for the merge's one-number keys (from 2^47 on): merged in stretches, in the same order
        std::vector<uint8_t> distant = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 3, 0x7F, 0xFF };
        const int steps = small_memory() ? 530000 : 1100000;   // of 268,435,455 ticks: past 2^48; with little memory just past 2^47
        for (int t = 0; t < 3; ++t) {
            std::vector<uint8_t> b;
            if (t == 0) { const uint8_t tempo[] = { 0, 0xFF, 0x51, 3, 0, 0, 1 }; b.insert(b.end(), tempo, tempo + 7); }
            for (int i = 0; i < steps; ++i) {   // tracks 0 and 1 on the same ticks, track 2 only at the start
                if (t == 2 && i == 5) break;
                b.push_back(0xFF); b.push_back(0xFF); b.push_back(0xFF); b.push_back(0x7F);
                b.push_back(static_cast<uint8_t>(0x90 | t)); b.push_back(static_cast<uint8_t>(40 + i % 40)); b.push_back(64);
            }
            const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
            b.insert(b.end(), end, end + 4);
            distant.push_back('M'); distant.push_back('T'); distant.push_back('r'); distant.push_back('k');
            put32(distant, static_cast<uint32_t>(b.size()));
            distant.insert(distant.end(), b.begin(), b.end());
        }
        TestThreads starter(8);
        const ParallelRun f1 = merge_load(distant, &starter, 4, 0, 0);
        bool inOrder = f1.ok && f1.song->store.count() == 2 * int64_t(steps) + 5;
        for (int64_t i = 15; inOrder && i < f1.song->store.count(); ++i) {   // after the 15 events of the three tracks: 0, 1, 0, 1...
            const int64_t step = (i - 15) / 2 + 6;
            inOrder = f1.song->store.records.tick_at(i) == step * 268435455 && f1.song->store.records.message_at(i).track == (i - 15) % 2;
        }
        // About 50 MB for a million events, the fewest that pass 2^47: a 486 with 32 MB could or could not load them (12-24). There the refusal is right.
        if (small_memory() && !f1.ok && f1.error.type == "OutOfMemoryException")
            std::printf("test_parallel_merge: NOT RUN on this PC (small memory): the order of ticks from 2^47 on; the load ended with \"%s\"\n", f1.error.message.c_str());
        else check(inOrder, ("merge: ticks from 2^47 on keep the order tick, then track" + (f1.ok ? " (" + std::to_string(f1.song->store.count()) + " events)" : " (not loaded: " + f1.error.type + ", " + f1.error.message + ")")).c_str());
    }
    {   // a range failing (as if out of memory): the ranges before it are kept, the rest is merged on the loading thread
        for (int fault : { 0, 1, 2 }) {
            TestThreads starter(8);
            midibn::MergeStatistics stats;
            const ParallelRun pf = merge_load(file, &starter, 3, 1000, 0, &stats, fault);
            const std::string what = " (range " + std::to_string(fault) + " fails)";
            check(pf.ok && same_song(*one.song, *pf.song) && same_indexes(*one.song, *pf.song) && pf.calls == one.calls,
                ("parallel merge: a failed range gives the same song" + what).c_str());
            check(fault == 0 ? stats.redone_waves > 0 && stats.partly_redone_waves == 0
                             : stats.partly_redone_waves > 0 && stats.redone_waves == 0,
                ("parallel merge: the ranges before a failed one are kept" + what).c_str());
        }
    }
    {   // the system refusing threads: fewer merge workers, or none (the one-thread merge)
        for (int refuseAfter : { 4, 5, 6 }) {
            TestThreads starter(8, refuseAfter);
            midibn::MergeStatistics stats;
            const ParallelRun pr = merge_load(file, &starter, 4, 1000, 0, &stats);
            check(pr.ok && same_song(*one.song, *pr.song) && same_indexes(*one.song, *pr.song) && pr.calls == one.calls &&
                starter.refused.load() > 0, "parallel merge: refused threads give the same song");
            check(stats.workers == (refuseAfter == 4 ? 0 : refuseAfter - 4 + 1),
                "parallel merge: as many merge workers as threads started");
        }
    }
    {   // an event time too large inside a wave: the same error, after the same reports, as on one thread
        std::vector<uint8_t> big = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 3, 0x00, 0x01 };   // 1 tick per quarter
        for (int t = 0; t < 3; ++t) {
            std::vector<uint8_t> b;
            if (t == 0) { const uint8_t tempo[] = { 0, 0xFF, 0x51, 3, 0xFF, 0xFF, 0xFF }; b.insert(b.end(), tempo, tempo + 7); }
            for (int i = 0; i < 3000; ++i) {   // not scaled: the time must grow past 2^63 microseconds before the error
                if (t == 1 || i % 3 == 0) { b.push_back(0xFF); b.push_back(0xFF); b.push_back(0xFF); b.push_back(0x7F); }
                else b.push_back(0);   // most events of tracks 0 and 2 three to a tick
                b.push_back(static_cast<uint8_t>(0x90 | t)); b.push_back(static_cast<uint8_t>(40 + i % 40));
                b.push_back(static_cast<uint8_t>(i % 2 ? 0 : 64));
            }
            const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
            b.insert(b.end(), end, end + 4);
            big.push_back('M'); big.push_back('T'); big.push_back('r'); big.push_back('k');
            put32(big, static_cast<uint32_t>(b.size()));
            big.insert(big.end(), b.begin(), b.end());
        }
        const ParallelRun o1 = merge_load(big, nullptr, 0, 0, 0);
        check(!o1.ok && o1.error.type == "OverflowException", "parallel merge: the one-thread load reports the time too large");
        for (int64_t wave : { int64_t(50), int64_t(700) }) {
            TestThreads starter(8);
            const ParallelRun op = merge_load(big, &starter, 3, wave, 0);
            check(!op.ok && op.error.type == o1.error.type && op.error.message == o1.error.message && op.calls == o1.calls,
                "parallel merge: a time too large inside a wave gives the same error and reports");
        }
    }
    {   // a time too large is refused at the event that has it, not after the rest of the song: 20,000
        // events before it (one report at 16,384) and 20,000 after it (no report at 32,768); one event more than fits
        std::vector<uint8_t> late = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0x00, 0x01 };
        for (int t = 0; t < 2; ++t) {
            std::vector<uint8_t> b;
            if (t == 0) { const uint8_t tempo[] = { 0, 0xFF, 0x51, 3, 0xFF, 0xFF, 0xFF }; b.insert(b.end(), tempo, tempo + 7); }
            for (int i = 0; i < 40000; ++i) {
                // Track 1: 4,000 steps of 268,435,455 ticks of 16.777215 s: past 2^63 microseconds after 2,048 of them.
                if (t == 1 && i >= 20000 && i < 24000) { b.push_back(0xFF); b.push_back(0xFF); b.push_back(0xFF); b.push_back(0x7F); }
                else b.push_back(0);
                b.push_back(static_cast<uint8_t>(0x90 | t)); b.push_back(static_cast<uint8_t>(40 + i % 40)); b.push_back(64);
                if (t == 0 && i == 0) break;
            }
            const uint8_t end[] = { 0, 0xFF, 0x2F, 0 };
            b.insert(b.end(), end, end + 4);
            late.push_back('M'); late.push_back('T'); late.push_back('r'); late.push_back('k');
            put32(late, static_cast<uint32_t>(b.size()));
            late.insert(late.end(), b.begin(), b.end());
        }
        const ParallelRun l1 = merge_load(late, nullptr, 0, 0, 0);
        bool before = false, after = false;
        for (const std::string& call : l1.calls) {
            if (call.compare(0, 7, "Merging") != 0) continue;
            before = before || call.find(" 16384/40001") != std::string::npos;
            after = after || call.find(" 32768/40001") != std::string::npos;
        }
        check(!l1.ok && l1.error.type == "OverflowException" && before && !after,
            "a time too large is refused at the event that has it (a report at 16,384, none at 32,768)");
        TestThreads starter(8);
        const ParallelRun lp = merge_load(late, &starter, 3, 5000, 0);
        check(!lp.ok && lp.error.message == l1.error.message && lp.calls == l1.calls,
            "a time too large is refused at the same place on several threads");
    }
    // Cancellation at checks inside the merge (the parse makes a few hundred) and before it.
    int checksBeforeMerge = 0;
    for (const std::string& call : one.calls) {
        if (call.compare(0, 7, "Merging") == 0) break;
        if (call == "check") ++checksBeforeMerge;
    }
    for (int at : { 1, checksBeforeMerge, checksBeforeMerge + 1, checksBeforeMerge + 2, checksBeforeMerge + 5,
                    checksBeforeMerge + 9 }) {
        const ParallelRun c1 = merge_load(file, nullptr, 0, 0, at);
        TestThreads t(8);
        const ParallelRun cp = merge_load(file, &t, 3, 20000, at);
        check(!c1.ok && midibn::is_cancellation(c1.error), "parallel merge: one-thread load cancelled");
        check(!cp.ok && midibn::is_cancellation(cp.error) && cp.error.message == c1.error.message,
            "parallel merge: cancelled with the same message");
        check(cp.calls == c1.calls, "parallel merge: the same calls up to the cancellation");
    }
}

} // namespace

// ------------------------------------------------------------ parallel merge for every song (DD-567)

void test_merge_without_minimum()
{
    // Tiny songs: one track, a handful of events, only end markers. The automatic setting (waves of a 128th of the
    // song, at least one event) now merges them on several threads; the song must be the one-thread song.
    std::vector<std::vector<uint8_t>> files;
    files.push_back(merge_test_file(1, 3));
    files.push_back(merge_test_file(2, 5));
    files.push_back(merge_test_file(5, 40));
    files.push_back({ 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0, 96,
        'M', 'T', 'r', 'k', 0, 0, 0, 4, 0, 0xFF, 0x2F, 0, 'M', 'T', 'r', 'k', 0, 0, 0, 4, 0, 0xFF, 0x2F, 0 });
    for (size_t i = 0; i < files.size(); ++i) {
        const ParallelRun one = merge_load(files[i], nullptr, 0, 0, 0);
        TestThreads starter(4);
        midibn::MergeStatistics statistics;
        const ParallelRun many = merge_load(files[i], &starter, 0, 0, 0, &statistics);
        const std::string label = "merge without minimum: tiny song " + std::to_string(i);
        check(one.ok && many.ok && same_song(*one.song, *many.song), (label + " is the one-thread song").c_str());
        check(statistics.workers > 1, (label + " used the parallel merge").c_str());
    }
}

// ------------------------------------------------------------ loading damaged files (DD-566)

std::vector<uint8_t> smf_header(int tracks, int format = 1)
{
    return { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, static_cast<uint8_t>(format), static_cast<uint8_t>(tracks >> 8),
        static_cast<uint8_t>(tracks), 0, 96 };
}

// A track chunk with `body`; `stated` < 0: the true length.
std::vector<uint8_t> track_chunk(const std::vector<uint8_t>& body, int64_t stated = -1)
{
    const uint32_t length = static_cast<uint32_t>(stated < 0 ? static_cast<int64_t>(body.size()) : stated);
    std::vector<uint8_t> c = { 'M', 'T', 'r', 'k', static_cast<uint8_t>(length >> 24), static_cast<uint8_t>(length >> 16),
        static_cast<uint8_t>(length >> 8), static_cast<uint8_t>(length) };
    c.insert(c.end(), body.begin(), body.end());
    return c;
}

std::vector<uint8_t> join(std::initializer_list<std::vector<uint8_t>> parts)
{
    std::vector<uint8_t> all;
    for (const std::vector<uint8_t>& p : parts) all.insert(all.end(), p.begin(), p.end());
    return all;
}

struct LenientRun {
    bool ok = false;
    bool preflight_ok = false;
    midibn::LoadError error;
    midibn::LoadError preflight_error;
    std::unique_ptr<midibn::Song> song;
};

// Loads directly and through the inspection pass (forced), which must agree.
LenientRun lenient_load(const std::vector<uint8_t>& file)
{
    LenientRun run;
    MemoryByteSource source(file);
    midibn::LoadOptions options;
    run.song.reset(new midibn::Song());
    run.ok = midibn::load_song(source, options, *run.song, run.error);
    midibn::LoadFlowOptions flow;
    flow.force_preflight = true;
    std::unique_ptr<midibn::Song> second(new midibn::Song());
    run.preflight_ok = midibn::load_with_preflight(source, 8, flow, *second, run.preflight_error) ==
        midibn::LoadFlowResult::Loaded;
    if (run.ok && run.preflight_ok)
        run.preflight_ok = second->store.count() == run.song->store.count() &&
            second->track_count == run.song->track_count && second->duration_us == run.song->duration_us;
    return run;
}

void expect_repaired(const char* what, const std::vector<uint8_t>& file, int64_t events, int tracks,
    const std::function<bool(const midibn::LoadRepairs&)>& repairs)
{
    LenientRun run = lenient_load(file);
    const std::string label = std::string("lenient loading: ") + what;
    check(run.ok, (label + " loads").c_str());
    if (!run.ok) { std::printf("  error: %s\n", run.error.message.c_str()); return; }
    check(run.preflight_ok, (label + " loads the same through the inspection pass").c_str());
    check(run.song->store.count() == events, (label + " keeps the complete events").c_str());
    check(run.song->track_count == tracks, (label + " track count").c_str());
    check(repairs(run.song->repairs), (label + " repairs counted").c_str());
}

void expect_refused(const char* what, const std::vector<uint8_t>& file, const std::string& message)
{
    LenientRun run = lenient_load(file);
    const std::string label = std::string("lenient loading: ") + what;
    check(!run.ok && run.error.message == message, (label + " is still refused with the strict reading's error").c_str());
    if (run.ok || run.error.message != message) std::printf("  got: %s\n", run.ok ? "loaded" : run.error.message.c_str());
    check(!run.preflight_ok && run.preflight_error.message == message, (label + " refused by the inspection pass").c_str());
}

// What a copy made as text does to a file: a 0D put before every 0A (spare 0x0D), or a 0A after every 0D (0x0A).
std::vector<uint8_t> text_copy(const std::vector<uint8_t>& file, uint8_t spare)
{
    std::vector<uint8_t> out;
    for (uint8_t b : file) {
        if (spare == 0x0D && b == 0x0A) out.push_back(0x0D);
        out.push_back(b);
        if (spare == 0x0A && b == 0x0D) out.push_back(0x0A);
    }
    return out;
}

bool same_events(const midibn::Song& a, const midibn::Song& b)
{
    if (a.store.count() != b.store.count() || a.track_count != b.track_count || a.duration_us != b.duration_us ||
        a.note_count != b.note_count) return false;
    for (int64_t i = 0; i < a.store.count(); ++i) {
        const auto x = a.store.records.message_at(i), y = b.store.records.message_at(i);
        if (x.packed != y.packed || x.track != y.track || a.store.records.tick_at(i) != b.store.records.tick_at(i)) return false;
    }
    return true;
}

void test_lenient_loading()
{
    using midibn::LoadRepairs;
    const std::vector<uint8_t> notes = { 0, 0x90, 60, 64, 0x60, 0x80, 60, 64 };       // 2 events
    const std::vector<uint8_t> eot = { 0, 0xFF, 0x2F, 0 };
    const std::vector<uint8_t> good = join({ notes, eot });

    {   // A file without damage: no repairs.
        LenientRun run = lenient_load(join({ smf_header(1), track_chunk(good) }));
        check(run.ok && !run.song->repairs.any(), "lenient loading: an undamaged file has no repairs");
    }
    // Retry 2: a note-on cut short by a program change; read as on a MIDI cable, the track stays in
    // step (4 events kept, the incomplete note-on dropped).
    expect_repaired("a channel message cut short by a status byte",
        join({ smf_header(2), track_chunk(join({ { 0, 0x90, 60, 64, 0, 0x90, 61, 0xC0, 0x19, 0, 0xC0, 0x19,
            0x60, 0x80, 60, 64 }, eot })), track_chunk(good) }), 6, 2,
        [](const LoadRepairs& r) { return r.messages_dropped == 1 && r.values_limited == 0 && r.tracks_cut_at_damage == 0; });
    // Retry 3: data without a running status after a system message; the track keeps its events up to the damage
    // (3 events) and the next track is read from the track's stated end.
    expect_repaired("a track cut at damaged data",
        join({ smf_header(2), track_chunk(join({ notes, { 0, 0xF1, 0, 0x40, 0, 0, 0x90, 62, 64 }, eot })),
            track_chunk(good) }), 5, 2,
        [](const LoadRepairs& r) { return r.tracks_cut_at_damage == 1 && r.messages_dropped == 0; });
    expect_repaired("a stray byte after the end marker (\"FF 2F 00 00\")",
        join({ smf_header(1), track_chunk(join({ good, { 0 } })) }), 2, 1,
        [](const LoadRepairs& r) { return r.loose_track_ends == 1 && r.tracks_cut_short == 0; });
    expect_repaired("a lone delta time at the end of a track (no end marker)",
        join({ smf_header(2), track_chunk(join({ notes, { 0x40 } })), track_chunk(good) }), 4, 2,
        [](const LoadRepairs& r) { return r.loose_track_ends == 1; });
    expect_repaired("a file cut off inside an event",
        join({ smf_header(1), track_chunk(join({ notes, { 0, 0x90, 62 } }), 40) }), 2, 1,
        [](const LoadRepairs& r) { return r.tracks_cut_short == 1; });
    expect_repaired("an end marker with a damaged length (\"FF 2F FF 00\")",
        join({ smf_header(1), track_chunk(join({ notes, { 0, 0xFF, 0x2F, 0xFF, 0 } })) }), 2, 1,
        [](const LoadRepairs& r) { return r.tracks_cut_short == 1; });
    expect_repaired("a stated length 5 bytes too long (into the next track's header)",
        join({ smf_header(2), track_chunk(good, static_cast<int64_t>(good.size()) + 5), track_chunk(good) }), 4, 2,
        [](const LoadRepairs& r) { return r.lengths_corrected == 1; });
    expect_repaired("a stated length 3 bytes too short (ends inside an event)",
        join({ smf_header(2), track_chunk(good, static_cast<int64_t>(good.size()) - 3), track_chunk(good) }), 4, 2,
        [](const LoadRepairs& r) { return r.lengths_corrected == 1; });
    expect_repaired("a stated length running past the end of the file",
        join({ smf_header(1), track_chunk(good, 5000) }), 2, 1,
        [](const LoadRepairs& r) { return r.tracks_cut_short == 1; });
    {
        const std::vector<uint8_t> loud = { 0, 0x90, 60, 0xF0, 0x60, 0x80, 60, 64, 0, 0xFF, 0x2F, 0 };
        expect_repaired("a velocity above 127", join({ smf_header(1), track_chunk(loud) }), 2, 1,
            [](const LoadRepairs& r) { return r.values_limited == 1; });
        LenientRun run = lenient_load(join({ smf_header(1), track_chunk(loud) }));
        check(run.ok && run.song->note_count == 1 && ((run.song->store.records.message_at(0).packed >> 16) & 0xFF) == 127,
            "lenient loading: the velocity above 127 is read as 127");
    }
    {
        std::vector<uint8_t> macBinary(128, 0x11);
        macBinary[1] = 'x';
        expect_repaired("128 bytes before the header (MacBinary)",
            join({ macBinary, smf_header(1), track_chunk(good) }), 2, 1,
            [](const LoadRepairs& r) { return r.leading_bytes; });
    }
    expect_repaired("a chunk that is not a track between the tracks",
        join({ smf_header(2), track_chunk(good), { 'X', 'F', 'I', 'H', 0, 0, 0, 3, 1, 2, 3 }, track_chunk(good) }), 4, 2,
        [](const LoadRepairs& r) { return r.unknown_chunks == 1; });
    expect_repaired("a header naming more tracks than the file holds",
        join({ smf_header(3), track_chunk(good) }), 2, 1,
        [](const LoadRepairs& r) { return r.missing_tracks == 2; });
    expect_repaired("zero bytes where the remaining tracks should be",
        join({ smf_header(3), track_chunk(good), std::vector<uint8_t>(20, 0) }), 2, 1,
        [](const LoadRepairs& r) { return r.missing_tracks == 2; });

    // a file once copied as text. The songs hold 0A and 0D as note numbers, velocities, a delta time and
    // (the 10-byte track) a stated length.
    const std::vector<uint8_t> tens = join({ { 0, 0x90, 0x0A, 0x40, 0x0A, 0x80, 0x0A, 0x40, 0, 0x90, 0x0D, 0x0A,
        0x0D, 0x80, 0x0D, 0x40 }, eot });                                                              // 4 events
    const std::vector<uint8_t> tenLong = { 0, 0xC0, 0x0A, 0x0A, 0xC0, 0x0D, 0, 0xFF, 0x2F, 0 };       // 2 events, 10 bytes
    const std::vector<uint8_t> whole = join({ smf_header(3), track_chunk(tenLong), track_chunk(tens), track_chunk(good) });
    const LenientRun reference = lenient_load(whole);
    check(reference.ok && !reference.song->repairs.any() && reference.song->store.count() == 8,
        "text copy: the song itself, with a genuine 0D 0A in it, loads without repairs");
    for (const uint8_t spare : { uint8_t(0x0D), uint8_t(0x0A) }) {
        const std::string kind = spare == 0x0D ? "0D before every 0A" : "0A after every 0D";
        const std::vector<uint8_t> damaged = text_copy(whole, spare);
        const int64_t added = static_cast<int64_t>(damaged.size() - whole.size());
        check(added > 3, ("text copy: the damaged file is longer, " + kind).c_str());
        expect_repaired(("a file copied as text, " + kind).c_str(), damaged, 8, 3, [&](const LoadRepairs& r) {
            LoadRepairs only; only.spare_bytes = r.spare_bytes;
            return r.spare_bytes == added && only.any() && r.lengths_corrected == 0 && r.tracks_cut_short == 0 &&
                r.tracks_cut_at_damage == 0 && r.missing_tracks == 0 && r.values_limited == 0 && r.messages_dropped == 0; });
        const LenientRun run = lenient_load(damaged);
        check(run.ok && reference.ok && same_events(*run.song, *reference.song),
            ("text copy: every event is the original's, " + kind).c_str());
        check(run.ok && run.song->file_size == static_cast<int64_t>(damaged.size()),
            ("text copy: the file size shown is the file's own, " + kind).c_str());

        // In a RIFF (RMID) wrapper.
        std::vector<uint8_t> data = whole;
        if (data.size() & 1) data.push_back(0);
        const uint32_t n = static_cast<uint32_t>(data.size());
        const auto le = [](uint32_t v) { return std::vector<uint8_t>{ uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24) }; };
        const std::vector<uint8_t> riff = join({ { 'R', 'I', 'F', 'F' }, le(n + 12), { 'R', 'M', 'I', 'D', 'd', 'a', 't', 'a' }, le(n), data });
        const LenientRun wrapped = lenient_load(text_copy(riff, spare));
        check(wrapped.ok && wrapped.preflight_ok && reference.ok && same_events(*wrapped.song, *reference.song) &&
            wrapped.song->repairs.spare_bytes > 0, ("text copy: in a RIFF wrapper, " + kind).c_str());

        // Longer than one 64 KB block of the view, with the added byte on every side of the block's edge. On a slow
        // processor two blocks instead of three or more (40,000 events took 303 s on a 386).
        const int bigEvents = sc_part(2) == 2 ? 40000 : 17000;
        for (int shift = 0; shift < 4; ++shift) {
            std::vector<uint8_t> body = { 0, 0xFF, 0x01, static_cast<uint8_t>(shift) };   // a text of `shift` letters
            body.insert(body.end(), static_cast<size_t>(shift), 'x');
            for (int i = 0; i < bigEvents; ++i) {
                const uint8_t key = i % 3 == 0 ? 0x0A : i % 3 == 1 ? 0x0D : 0x40;
                body.insert(body.end(), { 0x0A, uint8_t(i % 2 ? 0x80 : 0x90), key, 0x0D });
            }
            const std::vector<uint8_t> big = join({ smf_header(2), track_chunk(join({ body, eot })), track_chunk(tens) });
            const LenientRun sound = lenient_load(big), restored = lenient_load(text_copy(big, spare));
            check(sound.ok && restored.ok && restored.preflight_ok && !sound.song->repairs.any() &&
                sound.song->store.count() > bigEvents && same_events(*sound.song, *restored.song),
                ("text copy: a file of several blocks, " + kind + ", shift " + std::to_string(shift)).c_str());
        }
        // More damage than the added bytes: refused as before, with the strict reading's error.
        const std::vector<uint8_t> refused = join({ smf_header(2), track_chunk(spare == 0x0D ? tenLong :
            std::vector<uint8_t>{ 0, 0xC0, 0x0A, 0x0A, 0xC0, 0x0D, 0, 0xC0, 5, 0, 0xFF, 0x2F, 0 }), { 1, 2, 3, 'k', 0, 0, 0, 0 }, track_chunk(good) });
        expect_refused(("a file copied as text with more damage, " + kind).c_str(), text_copy(refused, spare),
            "Invalid running status in track 0.");
    }
    // Either byte could be the added one, and only the header's track count (0A or 0D) holds it: the reading that uses
    // the whole file is right, not the one that would leave three tracks out.
    for (const int count : { 10, 13 }) {
        std::vector<uint8_t> song = smf_header(count);
        for (int t = 0; t < count; ++t) song = join({ song, track_chunk(good) });
        expect_repaired(("a file copied as text whose track count is the changed byte, " + std::to_string(count)).c_str(),
            text_copy(song, count == 13 ? 0x0A : 0x0D), 2 * count, count,
            [](const LoadRepairs& r) { return r.spare_bytes == 1 && r.missing_tracks == 0; });
    }
    // Another kind of damage in a file whose every 0A follows a 0D by itself: nothing is taken out.
    {
        const std::vector<uint8_t> pair = join({ smf_header(1), track_chunk({ 0, 0x90, 0x0D, 0x0A, 0x60, 0x80, 0x0D, 0x40, 0, 0xFF, 0x2F, 0, 0 }) });
        expect_repaired("a genuine 0D 0A in a file with a stray byte at its end", pair, 2, 1,
            [](const LoadRepairs& r) { return r.loose_track_ends == 1 && r.spare_bytes == 0; });
        const LenientRun run = lenient_load(pair);
        check(run.ok && run.song->store.count() == 2 && (run.song->store.records.message_at(0).packed & 0xFFFFFF) == 0x0A0D90,
            "text copy: the genuine 0D 0A is still there");
    }

    // "MTrk" with one wrong letter.
    const auto named = [](const std::vector<uint8_t>& body, const char* name) {
        std::vector<uint8_t> c = track_chunk(body);
        for (size_t i = 0; i < 4; ++i) c[i] = static_cast<uint8_t>(name[i]);
        return c;
    };
    const auto nameOnly = [](const LoadRepairs& r) {
        return r.track_names_corrected == 1 && r.unknown_chunks == 0 && r.missing_tracks == 0 && r.spare_bytes == 0; };
    expect_repaired("a damaged track label, the last track", join({ smf_header(2), track_chunk(good), named(tens, "MTrj") }), 6, 2, nameOnly);
    expect_repaired("a damaged track label, the first track", join({ smf_header(2), named(tens, "NTrk"), track_chunk(good) }), 6, 2, nameOnly);
    expect_repaired("a damaged track label that is not a letter", join({ smf_header(2), named(tens, "M\x14rk"), track_chunk(good) }), 6, 2, nameOnly);
    expect_repaired("two damaged track labels", join({ smf_header(3), named(tens, "MTsk"), track_chunk(good), named(good, "mTrk") }), 8, 3,
        [](const LoadRepairs& r) { return r.track_names_corrected == 2 && r.missing_tracks == 0; });
    // Not tracks: another kind of chunk with such a name stays skipped.
    const auto notTrack = [](const LoadRepairs& r) { return r.track_names_corrected == 0 && r.unknown_chunks == 1; };
    expect_repaired("a chunk named like a track, all real tracks present",
        join({ smf_header(2), track_chunk(good), named(tens, "MTrj"), track_chunk(good) }), 4, 2, notTrack);
    expect_repaired("a chunk named like a track that holds something else",
        join({ smf_header(2), track_chunk(good), named({ 1, 2, 3, 4, 5, 6 }, "MTrj") }), 2, 1, notTrack);
    expect_repaired("a chunk named like a track that only ends like one",
        join({ smf_header(2), track_chunk(good), named({ 1, 2, 3, 4, 0, 0xFF, 0x2F, 0 }, "MTrj") }), 2, 1, notTrack);
    expect_repaired("a chunk named like a track without an end marker",
        join({ smf_header(2), track_chunk(good), named(notes, "MTrj") }), 2, 1, notTrack);
    expect_repaired("a chunk with two wrong letters",
        join({ smf_header(2), track_chunk(good), named(tens, "MTxx") }), 2, 1, notTrack);

    // Truly broken tracks whose stated length ends at the next track (or the file's end): with retry 3 on (the
    // default) they load cut at the damage; with it off they keep the strict reading's error.
    const std::vector<uint8_t> overlong =
        join({ smf_header(1), track_chunk({ 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x90, 60, 64, 0, 0xFF, 0x2F, 0 }) });
    const std::vector<uint8_t> noStatus = join({ smf_header(1), track_chunk({ 0, 60, 64, 0, 0xFF, 0x2F, 0 }) });
    const std::vector<uint8_t> intoNext =   // a text event whose data runs over the next track's header
        join({ smf_header(2), track_chunk({ 0, 0x90, 60, 64, 0, 0xFF, 0x01, 10 }), track_chunk(good) });
    check(midibn::cut_tracks_at_damage(), "lenient loading: retry 3 (cutting at the damage) is on by default");
    const auto cutOnce = [](const LoadRepairs& r) { return r.tracks_cut_at_damage == 1; };
    // Cut at their very first event, these two leave nothing to play: since an earlier change they still load,
    // as a song with no events, so Analysis and the file information can show their details.
    expect_repaired("an overlong variable-length number, nothing left after the cut", overlong, 0, 1, cutOnce);
    expect_repaired("data bytes without a running status, nothing left after the cut", noStatus, 0, 1, cutOnce);
    // With a sound track beside them they load, the broken track cut.
    expect_repaired("an overlong variable-length number (cut at the damage)",
        join({ smf_header(2), track_chunk({ 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x90, 60, 64, 0, 0xFF, 0x2F, 0 }),
            track_chunk(good) }), 2, 2, cutOnce);
    expect_repaired("data bytes without a running status (cut at the damage)",
        join({ smf_header(2), track_chunk({ 0, 60, 64, 0, 0xFF, 0x2F, 0 }), track_chunk(good) }), 2, 2, cutOnce);
    expect_repaired("a track that runs into the next track (cut at the damage)", intoNext, 3, 2, cutOnce);
    midibn::set_cut_tracks_at_damage(false);
    expect_refused("an overlong variable-length number (retry 3 off)", overlong,
        "A MIDI variable-length quantity exceeds four bytes.");
    expect_refused("data bytes without a running status (retry 3 off)", noStatus, "Invalid running status in track 0.");
    expect_refused("a track that runs into the next track (retry 3 off)", intoNext, "The MIDI track ended unexpectedly.");
    expect_refused("a track cut at damaged data (retry 3 off)",
        join({ smf_header(2), track_chunk(join({ notes, { 0, 0xF1, 0, 0x40, 0, 0, 0x90, 62, 64 }, eot })),
            track_chunk(good) }), "Invalid running status in track 0.");
    midibn::set_cut_tracks_at_damage(true);

    // Still refused (truly broken), with the strict reading's error.
    expect_refused("an incomplete header", { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1 },
        "The file ended before its MIDI header was complete. It is damaged or not a complete MIDI file.");
    expect_refused("no tracks", smf_header(1), "Expected MIDI chunk MTrk.");
    expect_refused("no MIDI header at all", std::vector<uint8_t>(300, 0x41), "Expected MIDI chunk MThd.");
    expect_refused("bytes that are not a chunk where a track should start (text-mode transfer damage)",
        join({ smf_header(2), track_chunk(good), { 0x0D, 0x0A, 'M', 'T', 'r', 'k', 0, 0 }, track_chunk(good) }),
        "Expected MIDI chunk MTrk.");

    // The note shown after the file figures (working text for the user to confirm).
    LoadRepairs r;
    check(midibn::format::format_load_repairs(r).empty(), "lenient loading: no note without repairs");
    r.loose_track_ends = 1;
    r.values_limited = 14;
    r.tracks_cut_short = 2;
    check(midibn::format::format_load_repairs(r) ==
        "Loaded with repairs: 1 track end tidied, 14 values above 127 limited, 2 tracks cut short",
        "lenient loading: the note's wording");
    r = LoadRepairs();
    r.messages_dropped = 1;
    r.tracks_cut_at_damage = 2;
    check(midibn::format::format_load_repairs(r) ==
        "Loaded with repairs: 1 incomplete message dropped, 2 tracks cut at damaged data",
        "lenient loading: the retries' wording");
    r = LoadRepairs();
    r.spare_bytes = 1;
    r.track_names_corrected = 1;
    check(midibn::format::format_load_repairs(r) ==
        "Loaded with repairs: 1 damaged track label corrected, 1 spare byte removed", "lenient loading: the new repairs' wording, one");
    r.spare_bytes = 1234;
    r.track_names_corrected = 2;
    check(midibn::format::format_load_repairs(r) ==
        "Loaded with repairs: 2 damaged track labels corrected, 1,234 spare bytes removed", "lenient loading: the new repairs' wording, several");
}

// ---- The parallel inspection: the same counts, reports and errors as on one thread.
struct InspectRun {
    bool ok = false;
    midibn::PreflightCounts counts;
    midibn::LoadError error;
    std::vector<std::string> calls;
};

InspectRun parallel_inspect(const std::vector<uint8_t>& file, midibn::platform::EngineServices* threads,
    int parseThreads, int cancelAtCheck)
{
    InspectRun run;
    MemoryByteSource source(file);
    RecordingMonitor monitor(cancelAtCheck);
    midibn::LoadOptions options;
    options.threads = threads;
    options.parse_threads = parseThreads;
    options.parse_window_bytes = 4 << 20;   // tracks up to 1 MiB go to the helpers
    run.ok = midibn::preflight_scan(source, run.counts, run.error, &monitor, &options);
    run.calls = monitor.calls;
    return run;
}

bool same_counts(const midibn::PreflightCounts& a, const midibn::PreflightCounts& b)
{
    return a.file_size == b.file_size && a.format == b.format && a.track_count == b.track_count &&
        a.division == b.division && a.dispatchable_events == b.dispatchable_events && a.note_ons == b.note_ons &&
        a.final_long_payload_bytes == b.final_long_payload_bytes &&
        a.final_long_payload_events == b.final_long_payload_events &&
        a.provisional_payload_bytes == b.provisional_payload_bytes && a.tempo_changes == b.tempo_changes &&
        a.source_value_entries == b.source_value_entries && a.chase_state_entries == b.chase_state_entries &&
        a.chase_parameter_value_entries == b.chase_parameter_value_entries &&
        a.running_status_repairs == b.running_status_repairs && a.routing_lanes == b.routing_lanes &&
        a.routing_patch_state_events == b.routing_patch_state_events &&
        a.routing_patch_timeline_upper_bound == b.routing_patch_timeline_upper_bound &&
        a.routing_generated_state_upper_bound == b.routing_generated_state_upper_bound &&
        a.events_by_track == b.events_by_track && a.payload_bytes_by_track == b.payload_bytes_by_track &&
        a.tempo_changes_by_track == b.tempo_changes_by_track && a.source_entries_by_slot == b.source_entries_by_slot &&
        a.routing_note_lanes_by_channel == b.routing_note_lanes_by_channel &&
        a.routing_patch_state_events_by_channel == b.routing_patch_state_events_by_channel;
}

void test_parallel_inspection()
{
    for (const std::vector<uint8_t>& file : { parallel_test_file(6, 40000), merge_test_file(9, 30000) }) {
        const InspectRun one = parallel_inspect(file, nullptr, 0, 0);
        check(one.ok && one.counts.dispatchable_events > 0, "parallel inspection: the one-thread inspection succeeds");
        TestThreads three(8);
        const InspectRun par = parallel_inspect(file, &three, 3, 0);
        check(three.started.load() == 3, "parallel inspection: three helpers started through the thread starter");
        check(par.ok && same_counts(one.counts, par.counts), "parallel inspection: every count identical");
        check(par.calls == one.calls, "parallel inspection: progress reports and cancellation checks identical");
        TestThreads single(1);
        const InspectRun singleRun = parallel_inspect(file, &single, 0, 0);
        check(single.started.load() == 0 && singleRun.ok && same_counts(one.counts, singleRun.counts) &&
            singleRun.calls == one.calls, "parallel inspection: one usable processor counts on this thread as before");
    }
    const std::vector<uint8_t> file = parallel_test_file(6, 40000);
    for (int at : { 1, 2, 5, 9, 14 }) {
        const InspectRun c1 = parallel_inspect(file, nullptr, 0, at);
        TestThreads t(8);
        const InspectRun cp = parallel_inspect(file, &t, 3, at);
        check(!c1.ok && midibn::is_cancellation(c1.error), "parallel inspection: one-thread inspection cancelled");
        check(!cp.ok && midibn::is_cancellation(cp.error) && cp.error.message == c1.error.message &&
            cp.calls == c1.calls, "parallel inspection: cancelled at the same check with the same calls");
    }
    // A damaged later track (retry 3 off, so the repairing reading refuses it too): the same error, after the same
    // reports.
    const std::vector<uint8_t> good = { 0, 0x90, 60, 64, 0x60, 0x80, 60, 64, 0, 0xFF, 0x2F, 0 };
    std::vector<uint8_t> big;
    for (int i = 0; i < 20000; ++i) big.insert(big.end(), { 0, 0x90, 60, 64, 1, 0x80, 60, 64 });
    big.insert(big.end(), { 0, 0xFF, 0x2F, 0 });
    const std::vector<uint8_t> damaged = join({ smf_header(5), track_chunk(big), track_chunk(big), track_chunk(good),
        track_chunk({ 0, 60, 64, 0, 0xFF, 0x2F, 0 }), track_chunk(big) });
    midibn::set_cut_tracks_at_damage(false);
    const InspectRun e1 = parallel_inspect(damaged, nullptr, 0, 0);
    TestThreads t(8);
    const InspectRun ep = parallel_inspect(damaged, &t, 3, 0);
    midibn::set_cut_tracks_at_damage(true);
    check(t.started.load() == 3, "parallel inspection: helpers started for the damaged file");
    check(!e1.ok && e1.error.message == "Invalid running status in track 3.",
        "parallel inspection: the one-thread inspection refuses the damaged track");
    check(!ep.ok && ep.error.message == e1.error.message && ep.calls == e1.calls,
        "parallel inspection: the same error after the same reports");
}

// ---- The lean inspection count (the user's option B): the same counts, warning figures,
// progress reports and errors as the previous counting (preflight_scan_reference) on varied, SysEx-heavy, running-status,
// truncated and damaged files, on one thread and with helpers.
struct LeanRng {
    uint32_t state;
    uint32_t next() { state = state * 1664525u + 1013904223u; return state >> 8; }
    uint32_t below(uint32_t n) { return next() % n; }
};

void put_vlq(std::vector<uint8_t>& out, uint32_t value);
using midibn::RecordMessage;
using midibn::RecordMessage;
using midibn::RecordSegments;
using midibn::TimedRecord;
// 16-byte stored events (32-bit time offsets from each segment's first record; wide segments as fallback).
// a list of stored records keeps times only with MIDIBN_STORED_MICROS (else the song's tempo map gives them,
// see test_rec14_seek), so the list-level checks of stored times apply only to that build.
#if MIDIBN_STORED_MICROS
static bool rec_micros_is(const RecordSegments& list, int64_t i, int64_t micros) { return list.micros_at(i) == micros; }
static bool rec_moff_is(const RecordSegments& list, int64_t i, uint32_t offset) { return list.stored_micros_offset(i) == offset; }
static TimedRecord rec_timed(const RecordSegments& list, int64_t i) { return list.timed_at(i); }
#else
static bool rec_micros_is(const RecordSegments&, int64_t, int64_t) { return true; }
static bool rec_moff_is(const RecordSegments&, int64_t, uint32_t) { return true; }
static TimedRecord rec_timed(const RecordSegments& list, int64_t i)
{
    TimedRecord record;
    static_cast<RecordMessage&>(record) = list.message_at(i);
    record.tick = list.tick_at(i);
    record.micros = 0;
    return record;
}
#endif
static bool rec16_same_at(const RecordSegments& list, int64_t i, const TimedRecord& y)
{
    const RecordMessage x = list.message_at(i);
    return list.tick_at(i) == y.tick && rec_micros_is(list, i, y.micros) && x.packed == y.packed && x.track == y.track &&
        x.metadata == y.metadata;
}

static TimedRecord rec16_record(int64_t tick, int64_t micros, uint32_t packed)
{
    TimedRecord r = {};
    r.tick = tick;
    r.micros = micros;
    // a message the loader could make (the stored word holds no other), chosen by `packed`: mostly
    // channel messages of every status, some F7 SysEx of 0 to 3 bytes and some song-position messages.
    r.track = static_cast<uint16_t>(packed & 0xFFFF);
    if (packed % 5 == 0) {
        const int length = static_cast<int>((packed >> 3) & 3);
        r.packed = (packed >> 8) & (length == 0 ? 0u : 0xFFFFFFu >> (8 * (3 - length)));
        r.metadata = RecordMessage::make_metadata(midibn::EventKind::SystemExclusive, -1, length, false, true);
    }
    else if (packed % 5 == 1) {
        r.packed = 0xF2u | (((packed >> 8) & 0x7F) << 8) | (((packed >> 16) & 0x7F) << 16);
        r.metadata = RecordMessage::make_metadata(midibn::EventKind::SystemMessage, -1, 3, false, false);
    }
    else {
        const uint32_t status = 0x80 + (packed >> 3) % 0x70;
        const int length = (status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0 ? 2 : 3;
        r.packed = status | (((packed >> 8) & 0x7F) << 8) | (length == 3 ? ((packed >> 16) & 0x7F) << 16 : 0u);
        r.metadata = RecordMessage::make_metadata(static_cast<midibn::EventKind>(((status & 0xF0) - 0x80) >> 4),
            static_cast<int>(status & 0x0F), length, false, false);
    }
    return r;
}

// A file whose tracks have very long gaps: track 0 jumps about 5.4 G ticks (20 deltas of 0x0FFFFFFF), track 1 jumps
// 1,000,000 ticks (about 87 minutes at the default tempo: over 32-bit microseconds), so segments of the per-track
// lists and of the song span more than 32-bit offsets hold.
static std::vector<uint8_t> rec16_gap_file(int tracks, int events)
{
    std::vector<uint8_t> file = smf_header(tracks);
    for (int t = 0; t < tracks; ++t) {
        std::vector<uint8_t> body;
        for (int i = 0; i < events; ++i) {
            if (t == 0 && i == events / 2)
                for (int k = 0; k < 20; ++k) { put_vlq(body, 0x0FFFFFFF); body.push_back(0xB0); body.push_back(7); body.push_back(100); }
            put_vlq(body, t == 1 && i == events * 5 / 12 ? 1000000u : static_cast<uint32_t>((i * 7 + t) % 5));
            const bool on = (i & 1) == 0;
            body.push_back(static_cast<uint8_t>((on ? 0x90 : 0x80) | (t & 15)));
            body.push_back(static_cast<uint8_t>(40 + (i / 2) % 40));
            body.push_back(on ? 90 : 0);
        }
        body.push_back(0); body.push_back(0xFF); body.push_back(0x2F); body.push_back(0);
        const std::vector<uint8_t> chunk = track_chunk(body);
        file.insert(file.end(), chunk.begin(), chunk.end());
    }
    return file;
}

void test_rec16()
{
    const int64_t cap = RecordSegments::kSegmentCapacity;
    check(sizeof(midibn::RecordGroup) == (MIDIBN_STORED_MICROS ? 14 : 10) * midibn::RecordGroup::kSize && sizeof(RecordMessage) == 8, "rec10: a stored event is 10 bytes (14 with stored times)");
    {
        // Block boundaries: every record reads back around and across segment starts; offsets are from each
        // segment's first record.
        RecordSegments list;
        const int64_t n = 3 * cap + 5;
        for (int64_t i = 0; i < n; ++i) list.append(rec16_record(1000 + i * 7, 5000000 + i * 11, static_cast<uint32_t>(i * 2654435761u)));
        bool same = true;
        for (int64_t i = 0; i < n; ++i)
            if (!rec16_same_at(list, i, rec16_record(1000 + i * 7, 5000000 + i * 11, static_cast<uint32_t>(i * 2654435761u)))) same = false;
        const TimedRecord t = rec_timed(list, cap);
        check(same && list.stored_tick_offset(cap) == 0 && rec_moff_is(list, cap, 0) && list.stored_tick_offset(cap - 1) == (cap - 1) * 7 &&
            rec_moff_is(list, cap + 1, 11) && t.tick == 1000 + cap * 7 && rec_micros_is(list, cap, 5000000 + cap * 11),
            "rec16: records read back across segment boundaries");
    }
    {
        // Wide fallback: segment 0 gets a tick span over 32 bits at record 100, so all its records (those written
        // before included) keep full times; segment 1 has an offset of exactly UINT32_MAX (fits); segment 2 has a
        // micros span of UINT32_MAX + 1 (wide); segment 3 has a time below its first one (wide).
        RecordSegments list;
        std::vector<TimedRecord> want;
        for (int64_t i = 0; i < 4 * cap; ++i) {
            const int64_t seg = i / cap, k = i % cap;
            int64_t tick = i, micros = i * 3;
            if (seg == 0 && k >= 100) tick += int64_t(5000000000);
            if (seg == 1 && k == 1) tick = cap + int64_t(UINT32_MAX);
            if (seg == 1 && k > 1) tick = cap + int64_t(UINT32_MAX);
            if (seg == 2 && k >= 7) micros = 2 * cap * 3 + int64_t(UINT32_MAX) + 1;
            if (seg == 3 && k == 9) micros = -5;
            want.push_back(rec16_record(tick, micros, static_cast<uint32_t>(i)));
            list.append(want.back());
        }
        bool same = true;
        for (int64_t i = 0; i < 4 * cap; ++i)
            if (!rec16_same_at(list, i, want[static_cast<size_t>(i)])) same = false;
        bool firstWide = true;
        for (int64_t k = 0; k < cap; ++k) if (list.stored_tick_offset(k) != 0 || !rec_moff_is(list, k, 0)) firstWide = false;
        check(same, "rec16: a segment whose span overflows 32 bits keeps every time (wide fallback)");
        check(firstWide && list.stored_tick_offset(cap + 1) == UINT32_MAX && rec_moff_is(list, 2 * cap + 7, 0) &&
            rec_moff_is(list, 3 * cap + 9, 0) && rec_moff_is(list, 3 * cap + 8, 0),
            "rec16: wide only where the span does not fit; UINT32_MAX still fits");
        list.trim_last_segment();
        RecordSegments head;   // adopt keeps the part's segment times and side tables
        for (int64_t i = 0; i < cap; ++i) head.append(rec16_record(i, i, 0));
        head.trim_last_segment();
        head.adopt(list);
        bool adopted = head.count() == 5 * cap && list.count() == 0;
        for (int64_t i = 0; adopted && i < 4 * cap; ++i)
            if (!rec16_same_at(head, cap + i, want[static_cast<size_t>(i)])) adopted = false;
        check(adopted, "rec16: adopting a list keeps its segment times and wide segments");
    }
    {
        // Very long gaps between segments need no fallback: each segment starts from its own full times.
        RecordSegments list;
        int64_t base = 0;
        for (int64_t i = 0; i < 3 * cap; ++i) {
            if (i % cap == 0) base = (i / cap) * (int64_t(1) << 50);
            list.append(rec16_record(base + i % cap, base / 3 + i % cap, 1));
        }
        bool same = true, narrow = true;
        for (int64_t i = 0; i < 3 * cap; ++i) {
            const int64_t b = (i / cap) * (int64_t(1) << 50);
            if (list.tick_at(i) != b + i % cap || !rec_micros_is(list, i, b / 3 + i % cap)) same = false;
            if (list.stored_tick_offset(i) != static_cast<uint32_t>(i % cap)) narrow = false;
        }
        check(same && narrow, "rec16: gaps of 2^50 ticks between segments read back without wide segments");
    }
    {
        {   // an event written by its stored word is the event written from its fields, for every
            // message kind, in narrow and wide segments, and copying word_at gives the same event again
            RecordSegments fields, words, copies;
            bool same = true, storable = true;
            std::vector<RecordMessage> messages;
            for (int status = 0x80; status < 0xFF; ++status) {
                const uint16_t metadata = midibn::detail::kWordMetadata.value[status];
                if (metadata == 0 || status == 0xF0 || status == 0xF7) continue;
                for (uint32_t velocity : { 0u, 1u, 127u })
                    messages.push_back(RecordMessage{ static_cast<uint32_t>(status) | (60u << 8) | (velocity << 16), 65535, metadata });
            }
            for (int length = 0; length <= 3; ++length)
                for (bool escape : { false, true })
                    messages.push_back(RecordMessage{ length == 0 ? 0u : 0x4030F0u & (0xFFFFFFu >> (8 * (3 - length))), 7,
                        RecordMessage::make_metadata(midibn::EventKind::SystemExclusive, -1, length, false, escape) });
            for (int64_t i = 0; i < 2 * cap; ++i) {
                TimedRecord r;
                static_cast<RecordMessage&>(r) = messages[static_cast<size_t>(i) % messages.size()];
                r.tick = i < cap + 50 ? i : i + (int64_t(1) << 33);   // the second segment becomes wide
                r.micros = i;
                storable = storable && r.storable();
                fields.append(r);
                words.append_word(r.tick, r.micros, r.stored_word(), r.track);
                copies.append_word(words.tick_at(i), i, words.word_at(i), r.track);
                const RecordMessage a = fields.message_at(i), b = words.message_at(i), c = copies.message_at(i);
                same = same && a.packed == r.packed && a.metadata == r.metadata && a.track == r.track &&
                    b.packed == a.packed && b.metadata == a.metadata && b.track == a.track &&
                    c.packed == a.packed && c.metadata == a.metadata && c.track == a.track;
            }
            for (int64_t i = 0; i < 2 * cap; ++i)
                same = same && words.tick_at(i) == fields.tick_at(i) && copies.tick_at(i) == fields.tick_at(i);
            check(storable && same && !words.is_wide(0) && words.is_wide(cap), "an event written by its stored word is the same event");
        }
        // The parallel merge's writes: positions reserved, segments written out of order by "threads"; try_place
        // refuses (writing nothing) what does not fit, place then makes the segment wide.
        RecordSegments list;
        list.reserve_slots(3 * cap);
        bool ok = true;
        for (int64_t i = 2 * cap; i < 3 * cap; ++i) ok = ok && list.try_place(i, rec16_record(i, i, 2));
        for (int64_t i = 0; i < cap; ++i) ok = ok && list.try_place(i, rec16_record(i, i, 0));
        for (int64_t i = cap; i < cap + 10; ++i) ok = ok && list.try_place(i, rec16_record(i, i, 1));
        const bool refused = !list.try_place(cap + 10, rec16_record(cap + 10 + (int64_t(1) << 33), cap + 10, 1));
        list.place(cap + 10, rec16_record(cap + 10 + (int64_t(1) << 33), cap + 10, 1));
        for (int64_t i = cap + 11; i < 2 * cap; ++i) list.place(i, rec16_record(i + (int64_t(1) << 33), i, 1));
        list.set_count(3 * cap);
        bool same = true;
        for (int64_t i = 0; i < 3 * cap; ++i) {
            const int64_t tick = i >= cap + 10 && i < 2 * cap ? i + (int64_t(1) << 33) : i;
            if (list.tick_at(i) != tick || !rec_micros_is(list, i, i) || list.message_at(i).packed != rec16_record(0, 0, static_cast<uint32_t>(i / cap)).packed) same = false;
        }
        check(ok && refused && same, "rec16: reserved positions written per segment, out of order, with a refused record");
    }
    {
        // Songs with very long gaps: the parallel merge across segment boundaries (waves and ranges that start
        // inside segments, ranges sent back to the loading thread by a wide segment) gives the one-thread song.
        // P21-386FRZ5: scaled to half (12,000 records: still three 4,096-record segments), the segment checks above are fixed-size
        const int gapEvents = g_light > 1 ? 3000 : 6000;
        const std::vector<uint8_t> file = rec16_gap_file(4, gapEvents);
        const ParallelRun one = merge_load(file, nullptr, 0, 0, 0);
        bool ordered = one.ok;
        int64_t maxTick = 0;
        for (int64_t i = 1; ordered && i < one.song->store.count(); ++i) {
            if (one.song->store.records.tick_at(i) < one.song->store.records.tick_at(i - 1) ||
                one.song->store.records.micros_at(i) < one.song->store.records.micros_at(i - 1)) ordered = false;
            maxTick = std::max(maxTick, one.song->store.records.tick_at(i));
        }
        check(ordered && one.song->store.count() >= 4 * gapEvents + 20 && maxTick > int64_t(20) * 0x0FFFFFFF,
            "rec16: a song with very long gaps loads in order");
        for (int64_t wave : { int64_t(50), int64_t(1000), int64_t(5000), int64_t(1000000) }) {
            for (int threads : { 2, 3 }) {
                TestThreads starter(8);
                const ParallelRun par = merge_load(file, &starter, threads, wave, 0);
                const std::string what = " (waves of " + std::to_string(wave) + ", " + std::to_string(threads) + " threads)";
                check(par.ok && same_song(*one.song, *par.song) && same_indexes(*one.song, *par.song) && par.calls == one.calls,
                    ("rec16: a song with very long gaps merges in parallel to the one-thread song" + what).c_str());
            }
        }
        // Seek into the middle of segments (wide ones included): the binary search on times finds what a scan finds.
        const midibn::EventStore& store = one.song->store;
        const midibn::models::EventSource source(&store);
        const int32_t count = source.count();
        int mismatches = 0, probes = 0;
        for (int32_t i = 0; i < count; i += (g_light > 1 ? 150 : 397)) {   // scaled: a denser step in the half-size song, so as many probes
            for (int64_t d : { int64_t(-1), int64_t(0), int64_t(1) }) {
                const int64_t target = store.records.micros_at(i) + d;
                int32_t scan = 0;
                while (scan < count && store.records.micros_at(scan) < target) ++scan;
                if (source.lower_bound_by_time(target) != scan) ++mismatches;
                ++probes;
            }
        }
        check(mismatches == 0 && probes > 150, "rec16: seeking into the middle of segments finds the scan's event");
    }
}

// a file with every kind of stored message (channel messages of every kind, song-position messages, F0 and
// F7 SysEx of every inline length and long ones), tempo changes, and gaps that make segments wide (track 0: about 5.4 G
// ticks; track 1: 1,000,000 ticks, about 87 minutes).
static std::vector<uint8_t> rec14_seek_file(int events)
{
    std::vector<uint8_t> file = smf_header(3);
    for (int t = 0; t < 3; ++t) {
        std::vector<uint8_t> body;
        for (int i = 0; i < events; ++i) {
            if (t == 0 && i == events * 3 / 7)
                for (int k = 0; k < 20; ++k) { put_vlq(body, 0x0FFFFFFF); body.push_back(0xB0); body.push_back(7); body.push_back(100); }
            if (t == 0 && i % sc_part(500, 2) == 0) {   // a tempo change
                const uint32_t tempo = 300000 + static_cast<uint32_t>(i) * 37;
                put_vlq(body, 0);
                body.push_back(0xFF); body.push_back(0x51); body.push_back(3);
                body.push_back(static_cast<uint8_t>(tempo >> 16)); body.push_back(static_cast<uint8_t>(tempo >> 8)); body.push_back(static_cast<uint8_t>(tempo));
            }
            put_vlq(body, t == 1 && i == events * 5 / 14 ? 1000000u : static_cast<uint32_t>((i * 7 + t) % 5));
            const uint8_t a = static_cast<uint8_t>((i * 13 + t) & 0x7F), b = static_cast<uint8_t>((i * 29 + 5) & 0x7F);
            const int pick = (i * 7 + t * 3) % 17;
            if (t == 1 && pick < 3) {   // SysEx: F0 with 0 to 6 bytes after it, or F7 with 0 to 5 bytes
                const bool escape = pick == 2;
                const int length = escape ? (i / 17) % 6 : (i / 17) % 7;
                body.push_back(escape ? 0xF7 : 0xF0);
                put_vlq(body, static_cast<uint32_t>(length));
                for (int k = 0; k < length; ++k) body.push_back(static_cast<uint8_t>(k + 1 == length && !escape ? 0xF7 : (a + k) & 0x7F));
            }
            else if (t == 2 && pick == 3) { body.push_back(0xF2); body.push_back(a); body.push_back(b); }
            else {
                static const uint8_t kStatus[7] = { 0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0 };
                const uint8_t status = static_cast<uint8_t>(kStatus[pick % 7] | ((i + t) & 15));
                body.push_back(status);
                body.push_back(a);
                if ((status & 0xF0) != 0xC0 && (status & 0xF0) != 0xD0) body.push_back(b);
            }
        }
        body.push_back(0); body.push_back(0xFF); body.push_back(0x2F); body.push_back(0);
        file.push_back('M'); file.push_back('T'); file.push_back('r'); file.push_back('k');
        const uint32_t size = static_cast<uint32_t>(body.size());
        for (int s = 3; s >= 0; --s) file.push_back(static_cast<uint8_t>(size >> (8 * s)));
        file.insert(file.end(), body.begin(), body.end());
    }
    return file;
}

// random seeks. Events read at random positions (segment and 32-record group edges, wide segments, and
// after each, the next events in order) equal the same events read in one sequential pass, and seeks by time equal a
// binary search of the sequentially read times. Guards the stored layout (stages 3 and 4 of the smaller records).
void test_rec14_seek()
{
    const int events = sc_part(7000, 2);   // P21-386FRZ5: half the events (the counts of long and system events asked for) and fewer random seeks on a slow processor
    const std::vector<uint8_t> file = rec14_seek_file(events);
    const ParallelRun one = merge_load(file, nullptr, 0, 0, 0);
    check(one.ok, "rec14 seek: the file loads");
    if (!one.ok) return;
    const midibn::EventStore& store = one.song->store;
    const int64_t n = store.count();
    std::vector<midibn::EventRecord> ref;
    std::vector<int64_t> times;
    ref.reserve(static_cast<size_t>(n));
    times.reserve(static_cast<size_t>(n));
    int64_t longs = 0, inlineSysEx = 0, system = 0;
    for (int64_t i = 0; i < n; ++i) {
        ref.push_back(store.records[i]);
        times.push_back(store.records.micros_at(i));
        if (ref.back().payload_offset >= 0) ++longs;
        else if (ref.back().kind() == midibn::EventKind::SystemExclusive) ++inlineSysEx;
        else if (ref.back().kind() == midibn::EventKind::SystemMessage) ++system;
    }
    check(n > 3 * events && longs > 100 && inlineSysEx > 100 && system > 100 && times.back() > int64_t(0xFFFFFFFF),
        "rec14 seek: the file has long and inline SysEx, system messages and a span over 32-bit microseconds");
    {
        // (stage 4): the times computed from the tempo map. Reference: the merge's own clock (TempoClock) over
        // every event's tick in order, from the song's tempo changes; with MIDIBN_STORED_MICROS these are the stored
        // times. Read in order (each thread's cursor), backwards (every new tick a binary search of the map), from two
        // threads at once, and straight from the map: all equal on every event.
        std::vector<midibn::TempoRecord> changes;
        for (const midibn::TempoMapEntry& e : one.song->tempo_map)
            changes.push_back(midibn::TempoRecord{ e.tick, e.microseconds_per_quarter, e.track, e.order });
        midibn::TempoClock clock(changes, one.song->division);
        const midibn::TempoTimes& map = store.records.tempo_times();
        int64_t cursorMismatches = 0, backMismatches = 0, mapMismatches = 0, inside = 0, wide = 0;
        std::vector<int64_t> reference(static_cast<size_t>(n));
        for (int64_t i = 0; i < n; ++i) {
            int64_t micros = 0;
            clock.time_at(store.records.tick_at(i), micros);
            reference[static_cast<size_t>(i)] = micros;
            if (times[static_cast<size_t>(i)] != micros) ++cursorMismatches;
            if (map.micros_at(store.records.tick_at(i)) != micros) ++mapMismatches;
            if (store.records.is_wide(i)) ++wide;
        }
        for (int64_t i = n - 1; i >= 0; --i)
            if (store.records.micros_at(i) != reference[static_cast<size_t>(i)]) ++backMismatches;
        // tempo changes strictly between two events of one segment (the cursor crosses a change inside a segment)
        for (const midibn::TempoRecord& c : changes) {
            int64_t low = 0, high = n;
            while (low < high) {
                const int64_t middle = low + (high - low) / 2;
                if (store.records.tick_at(middle) < c.tick) low = middle + 1;
                else high = middle;
            }
            if (low > 0 && low < n && ((low - 1) >> 11) == (low >> 11) && store.records.tick_at(low - 1) < c.tick) ++inside;
        }
        std::atomic<int64_t> threadMismatches{ 0 };
        auto readAll = [&](bool backwards) {
            int64_t bad = 0;
            for (int pass = 0; pass < 3; ++pass)
                for (int64_t k = 0; k < n; ++k) {
                    const int64_t i = backwards ? n - 1 - k : k;
                    if (store.records.micros_at(i) != reference[static_cast<size_t>(i)]) ++bad;
                }
            threadMismatches += bad;
        };
        std::thread forward(readAll, false), backward(readAll, true);
        forward.join();
        backward.join();
        check(cursorMismatches == 0 && backMismatches == 0 && mapMismatches == 0 && threadMismatches == 0,
            "rec10: times read in order, backwards, from two threads and from the map equal the merge's clock on every event");
        check(changes.size() > 10 && inside > 5 && wide > 0 && map.segment_count() > 10,
            "rec10: the file has tempo changes inside segments and wide segments");
        // time -> tick: the first tick at or after a time, against the times around it
        uint64_t s = 0x1234567887654321ull;
        int64_t tickMismatches = 0;
        for (int k = 0; k < sc(20000, 2000); ++k) {
            s ^= s << 13; s ^= s >> 7; s ^= s << 17;
            const int64_t target = (s & 1) ? static_cast<int64_t>((s >> 1) % static_cast<uint64_t>(times.back() + 1000))
                : reference[static_cast<size_t>((s >> 1) % static_cast<uint64_t>(n))] + static_cast<int64_t>((s >> 40) & 3) - 1;
            int64_t tick = -1;
            const bool found = map.first_tick_at_or_after(target, tick);
            if (!found || map.micros_at(tick) < target || (tick > 0 && map.micros_at(tick - 1) >= target)) ++tickMismatches;
        }

        check(tickMismatches == 0,
            "rec10: the first tick at or after a time is exact");
        // the division-free form against TempoClock on synthetic maps: ppqn from 1 to 2^31 - 1, tempos
        // up to 2^31 - 1, ticks at and around every tempo change, far inside long segments and near 2^32 ticks
        // from a segment start (where the fast form hands over to the 128-bit step), in random order.
        int64_t fastMismatches = 0, fastChecks = 0;
        uint64_t z = 0xA5A5F00D12345678ull;
        auto rnd = [&z]() { z ^= z << 13; z ^= z >> 7; z ^= z << 17; return z; };
        const int ppqns[] = { 1, 2, 3, 24, 96, 480, 960, 32767, 65535, 1000003, 2147483647 };
        for (int ppqn : ppqns)
            for (int map = 0; map < 6; ++map) {
                std::vector<midibn::TempoRecord> list;
                int64_t at = 0;
                const int changeCount = static_cast<int>(rnd() % 12);
                for (int c = 0; c < changeCount; ++c) {
                    at += (rnd() % 4 == 0) ? 0 : static_cast<int64_t>(rnd() % ((map & 1) ? 6000000000ull : 5000ull));
                    const uint64_t r = rnd();
                    const int32_t tempo = (r % 5 == 0) ? static_cast<int32_t>(1 + (r >> 33) % 2147483647u) : static_cast<int32_t>(1 + (r >> 40) % 16777215u);
                    list.push_back(midibn::TempoRecord{ at, tempo, 0, c });
                }
                const midibn::TempoTimes times(list, ppqn);
                std::vector<int64_t> probes;
                for (const midibn::TempoRecord& c : list)
                    for (int64_t d : { int64_t(-1), int64_t(0), int64_t(1), int64_t(4294967295), int64_t(4294967296), int64_t(4294967297) })
                        if (c.tick + d >= 0) probes.push_back(c.tick + d);
                for (int k = 0; k < 40; ++k) probes.push_back(static_cast<int64_t>(rnd() % (static_cast<uint64_t>(at) + 20000000000ull)));
                for (int k = 0; k < 4; ++k) probes.push_back(static_cast<int64_t>(rnd() >> 1));
                for (size_t k = probes.size(); k > 1; --k) std::swap(probes[k - 1], probes[static_cast<size_t>(rnd() % k)]);
                for (int64_t tick : probes) {
                    midibn::TempoClock clock(list, ppqn);
                    int64_t expected = 0, got = 0;
                    const bool okExpected = clock.time_at(tick, expected);
                    const bool okGot = times.time_at(tick, got);
                    if (okExpected != okGot || expected != got || times.micros_at(tick) != (okExpected ? expected : INT64_MAX)) ++fastMismatches;   // a time too large for an Int64 is INT64_MAX, no longer 0
                    ++fastChecks;
                }
            }
        check(fastMismatches == 0 && fastChecks > 3000,
            "rec10fast: times without division equal TempoClock for any ppqn, tempo and tick (" + std::to_string(fastChecks) + " checks)");
        {   // a moved-from map is the default map (every time 0), safe to use, and the new one keeps the times
            midibn::TempoTimes from(std::vector<midibn::TempoRecord>{ midibn::TempoRecord{ 0, 500000, 0, 0 } }, 480);
            const int64_t before = from.micros_at(960);
            midibn::TempoTimes to(std::move(from));
            int64_t tick = -1;
            check(to.micros_at(960) == before && before == 1000000 && from.micros_at(960) == 0 && from.micros_at(1) == 0
                    && !from.first_tick_at_or_after(5, tick) && to.segment_count() == 1,
                "a moved-from TempoTimes is the default map; the new one keeps its times");
            midibn::TempoTimes assigned;
            assigned = std::move(to);
            check(assigned.micros_at(960) == before && to.micros_at(960) == 0,
                "a move-assigned-from TempoTimes is the default map too");
            // moving exchanges the lists; the moved-from object can be read, copied, assigned to and destroyed, and an
            // object that is gone leaves nothing pointing into its list.
            bool alright = true;
            for (int round = 0; round < 3; ++round) {
                std::unique_ptr<midibn::TempoTimes> source(new midibn::TempoTimes(std::vector<midibn::TempoRecord>{
                    midibn::TempoRecord{ 0, 500000, 0, 0 }, midibn::TempoRecord{ 480, 250000, 0, 1 } }, 480));
                midibn::TempoTimes target(std::vector<midibn::TempoRecord>{ midibn::TempoRecord{ 0, 1000000, 0, 0 } }, 480);
                if (round == 0) target = std::move(*source);
                std::unique_ptr<midibn::TempoTimes> made(round == 1 ? new midibn::TempoTimes(std::move(*source)) : new midibn::TempoTimes(target));
                midibn::TempoTimes copy(*source);
                const int64_t left = round == 2 ? 750000 : 0;   // round 2 moves nothing out of it
                alright = alright && copy.micros_at(960) == left && source->micros_at(960) == left;
                *source = midibn::TempoTimes(std::vector<midibn::TempoRecord>{ midibn::TempoRecord{ 0, 100000, 0, 0 } }, 480);
                alright = alright && source->micros_at(960) == 200000 && copy.micros_at(960) == left;
                source.reset();
                alright = alright && made->micros_at(960) == (round == 2 ? 2000000 : 750000) && made->micros_at(480) == (round == 2 ? 1000000 : 500000)
                    && target.micros_at(960) == (round == 0 ? 750000 : 2000000);
            }
            midibn::TempoTimes& self = assigned;
            assigned = std::move(self);
            check(alright && assigned.micros_at(960) == before, "a moved-from TempoTimes is read, copied, assigned to and destroyed safely");
        }
    }
    uint64_t seed = 0x9E3779B97F4A7C15ull;
    auto next_random = [&seed]() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    auto same_at = [&](const midibn::EventStore& s, int64_t i) {
        const midibn::EventRecord x = s.records[i];
        const midibn::EventRecord& y = ref[static_cast<size_t>(i)];
        bool same = x.tick == y.tick && x.micros == y.micros && x.payload_offset == y.payload_offset && x.track == y.track &&
            x.payload_length == y.payload_length && x.packed == y.packed && x.metadata == y.metadata && x.status == y.status &&
            s.records.tick_at(i) == y.tick && s.records.micros_at(i) == y.micros;
        const midibn::TimedRecord t = s.records.timed_at(i);
        const midibn::RecordMessage m = s.records.message_at(i);
        same = same && t.tick == y.tick && t.micros == y.micros && m.track == y.track && m.status() == y.status &&
            m.packed == t.packed && m.metadata == t.metadata && m.kind() == y.kind() && m.channel() == y.channel();
        const int length = std::min(3, static_cast<int>(y.payload_length));
        for (int k = 0; k < length; ++k)
            same = same && s.data_byte(i, k) == (y.payload_offset >= 0 ? store.payloads.at(y.payload_offset + k) : static_cast<uint8_t>(y.packed >> (8 * k)));
        return same;
    };
    std::vector<int64_t> positions;
    for (int64_t edge = 0; edge <= n; edge += midibn::RecordGroup::kSize)
        for (int64_t d : { int64_t(-1), int64_t(0), int64_t(1) })
            if (edge + d >= 0 && edge + d < n) positions.push_back(edge + d);
    for (int k = 0; k < sc(20000, 2000); ++k) positions.push_back(static_cast<int64_t>(next_random() % static_cast<uint64_t>(n)));
    for (size_t k = positions.size(); k > 1; --k) std::swap(positions[k - 1], positions[static_cast<size_t>(next_random() % k)]);
    int64_t mismatches = 0;
    for (int64_t p : positions)
        for (int64_t i = p; i < std::min(n, p + 40); ++i)
            if (!same_at(store, i)) ++mismatches;
    check(mismatches == 0 && positions.size() > static_cast<size_t>(sc(20000, 2000)), "rec14 seek: events read at random positions equal the sequential read");
    const midibn::models::EventSource source(&store);
    int64_t timeMismatches = 0;
    for (int k = 0; k < sc(20000, 2000); ++k) {
        const uint64_t r = next_random();
        const int64_t target = (r & 3) == 0 ? static_cast<int64_t>((r >> 2) % static_cast<uint64_t>(times.back() + 2))
            : times[static_cast<size_t>((r >> 2) % static_cast<uint64_t>(n))] + static_cast<int64_t>(r & 3) - 2;
        const int64_t expected = std::lower_bound(times.begin(), times.end(), target) - times.begin();
        if (source.lower_bound_by_time(target) != expected) ++timeMismatches;
    }
    check(timeMismatches == 0, "rec14 seek: seeks by time equal a binary search of the sequential read");
    for (int threads : { 2, 3 }) {
        TestThreads starter(8);
        const ParallelRun par = merge_load(file, &starter, threads, 1000, 0);
        int64_t parMismatches = par.ok && par.song->store.count() == n ? 0 : 1;
        for (size_t k = 0; parMismatches == 0 && k < positions.size(); k += 3)
            if (!same_at(par.song->store, positions[k])) ++parMismatches;
        check(parMismatches == 0, ("rec14 seek: a parallel merge's events at random positions equal the sequential read (" +
            std::to_string(threads) + " threads)").c_str());
    }
}

void put_vlq(std::vector<uint8_t>& out, uint32_t value)
{
    uint8_t bytes[4];
    int n = 0;
    do { bytes[n++] = static_cast<uint8_t>(value & 0x7F); value >>= 7; } while (value && n < 4);
    while (n > 1) out.push_back(static_cast<uint8_t>(bytes[--n] | 0x80));
    out.push_back(bytes[0]);
}

// A track of `events` events of every kind; `sysexShare` of 100 are SysEx (some over 64 KiB, across reader refills).
std::vector<uint8_t> lean_varied_track(uint32_t seed, int events, uint32_t sysexShare)
{
    LeanRng rng{ seed };
    std::vector<uint8_t> t;
    uint8_t running = 0;          // the status a data byte may follow (0 after SysEx and system messages)
    uint8_t lastChannel = 0;
    bool afterMeta = false;
    for (int i = 0; i < events; ++i) {
        const uint32_t deltaKind = rng.below(10);
        put_vlq(t, deltaKind < 6 ? rng.below(128) : deltaKind < 8 ? rng.below(16384) : deltaKind < 9 ? rng.below(1u << 21)
            : rng.below(1u << 28));
        const uint32_t kind = rng.below(100);
        if (kind < sysexShare) {
            const uint32_t size = rng.below(50) == 0 ? 65536 + rng.below(70000) : rng.below(8);
            t.push_back(rng.below(4) == 0 ? 0xF7 : 0xF0);
            put_vlq(t, size);
            for (uint32_t b = 0; b < size; ++b) t.push_back(static_cast<uint8_t>(rng.below(128)));
            running = 0; afterMeta = false;
        }
        else if (kind < sysexShare + 6) {
            static const uint8_t types[] = { 0x51, 0x51, 0x01, 0x03, 0x04, 0x58, 0x59, 0x7F, 0x2F };
            const uint8_t type = types[rng.below(9)];
            t.insert(t.end(), { 0xFF, type });
            if (type == 0x51 && rng.below(3) != 0) {
                t.push_back(3);
                const uint32_t z = rng.below(4) == 0 ? 0 : 1;   // tempo 0 now and then (not counted)
                t.insert(t.end(), { static_cast<uint8_t>(z * rng.below(256)), static_cast<uint8_t>(z * rng.below(256)),
                    static_cast<uint8_t>(z * rng.below(256)) });
            }
            else {
                const uint32_t size = type == 0x2F ? 0 : rng.below(300);
                put_vlq(t, size);
                for (uint32_t b = 0; b < size; ++b) t.push_back(static_cast<uint8_t>(rng.below(256)));
            }
            running = 0; afterMeta = true;
        }
        else if (kind < sysexShare + 8) {
            static const uint8_t system[] = { 0xF1, 0xF2, 0xF3, 0xF6, 0xF8, 0xFA, 0xFE };
            const uint8_t s = system[rng.below(7)];
            t.push_back(s);
            const int n = s == 0xF2 ? 2 : s == 0xF1 || s == 0xF3 ? 1 : 0;
            for (int b = 0; b < n; ++b) t.push_back(static_cast<uint8_t>(rng.below(128)));
            running = 0; afterMeta = false;
        }
        else {
            static const uint8_t highs[] = { 0x80, 0x90, 0x90, 0x90, 0x90, 0xA0, 0xB0, 0xB0, 0xC0, 0xD0, 0xE0 };
            uint8_t status = static_cast<uint8_t>(highs[rng.below(11)] | rng.below(rng.below(2) ? 16 : 3));
            // Running status (also the repair right after metadata, which the strict reading accepts).
            const bool reuse = (running != 0 && rng.below(2) == 0) || (afterMeta && lastChannel != 0 && rng.below(3) == 0);
            if (reuse) status = running != 0 ? running : lastChannel;
            else t.push_back(status);
            const int high = status & 0xF0;
            uint8_t first = static_cast<uint8_t>(rng.below(128));
            if (high == 0xB0 && rng.below(2) == 0) {
                static const uint8_t cc[] = { 0, 32, 7, 10, 11, 64, 121, 120, 122, 123, 6, 38, 96, 97, 100, 101, 119, 127 };
                first = cc[rng.below(18)];
            }
            t.push_back(first);
            if (high != 0xC0 && high != 0xD0)
                t.push_back(static_cast<uint8_t>(high == 0x90 && rng.below(4) == 0 ? 0 : rng.below(128)));
            running = status; lastChannel = status; afterMeta = false;
        }
    }
    t.insert(t.end(), { 0, 0xFF, 0x2F, 0 });
    return t;
}

bool lean_same_projection(const midibn::MemoryProjection& a, const midibn::MemoryProjection& b)
{
    return a.retained == b.retained && a.peak_low == b.peak_low && a.peak_high == b.peak_high &&
        a.provisional == b.provisional && a.merge_workspace == b.merge_workspace &&
        a.retained_names == b.retained_names && a.routing_retained == b.routing_retained &&
        a.routing_peak == b.routing_peak && a.retained_with_routing == b.retained_with_routing &&
        a.routing_peak_total == b.routing_peak_total && a.pointer_size == b.pointer_size &&
        a.architecture_risk == b.architecture_risk && a.warning_threshold == b.warning_threshold &&
        midibn::preflight_requires_warning(a) == midibn::preflight_requires_warning(b);
}

// One file through both countings, on one thread (helpers 0) or with helpers; true when everything is equal.
bool lean_matches_reference(const std::vector<uint8_t>& file, int helpers, bool* succeeded = nullptr)
{
    InspectRun runs[2];
    for (int lean = 0; lean < 2; ++lean) {
        MemoryByteSource source(file);
        RecordingMonitor monitor;
        TestThreads threads(8);
        midibn::LoadOptions options;
        options.threads = helpers > 0 ? &threads : nullptr;
        options.parse_threads = helpers;
        options.parse_window_bytes = parse_window_bytes();   // P21-386FRZ5
        InspectRun& run = runs[lean];
        run.ok = lean ? midibn::preflight_scan(source, run.counts, run.error, &monitor, &options)
                      : midibn::preflight_scan_reference(source, run.counts, run.error, &monitor, &options);
        run.calls = monitor.calls;
    }
    if (succeeded) *succeeded = runs[0].ok;
    bool same = runs[0].ok == runs[1].ok && runs[0].error.type == runs[1].error.type &&
        runs[0].error.message == runs[1].error.message && runs[0].calls == runs[1].calls &&
        same_counts(runs[0].counts, runs[1].counts);
    for (int64_t line : { int64_t(0), int64_t(1) << 20, int64_t(1) << 30 })
        for (int ps : { 8, 4 })
            same = same && lean_same_projection(midibn::preflight_estimate(runs[0].counts, ps, line),
                midibn::preflight_estimate(runs[1].counts, ps, line));
    return same;
}

void test_lean_inspection()
{
    std::vector<std::vector<uint8_t>> tracks;
    for (uint32_t i = 0; i < 6; ++i) tracks.push_back(lean_varied_track(100 + i, sc(30000, 2000), i == 2 ? 40 : 3));   // P21-386FRZ5: 1/g_light of the events on a slow processor
    const std::vector<uint8_t> varied = join({ smf_header(6), track_chunk(tracks[0]), track_chunk(tracks[1]),
        track_chunk(tracks[2]), track_chunk(tracks[3]), track_chunk(tracks[4]), track_chunk(tracks[5]) });
    bool ok = false;
    check(lean_matches_reference(varied, 0, &ok) && ok, "lean inspection: varied file, one thread, identical");
    check(lean_matches_reference(varied, 3), "lean inspection: varied file, three helpers, identical");
    const std::vector<uint8_t> sysex = join({ smf_header(1), track_chunk(lean_varied_track(7, sc(4000, 1000), 90)) });   // P21-9XONE6: 1/g_light of the events (at least 1,000: still about 18 SysEx messages over 64 KiB); unscaled it held about 7 MB of them
    check(lean_matches_reference(sysex, 0, &ok) && ok, "lean inspection: SysEx-heavy file identical");
    check(lean_matches_reference(parallel_test_file(6, sc(40000)), 3) && lean_matches_reference(merge_test_file(9, sc(30000)), 0),
        "lean inspection: the parallel and merge test files identical");
    // Truncated and damaged copies of a small varied file: every outcome (success, repair, error) identical.
    const std::vector<uint8_t> small = join({ smf_header(3), track_chunk(lean_varied_track(11, 400, 5)),
        track_chunk(lean_varied_track(12, 400, 5)), track_chunk(lean_varied_track(13, 400, 5)) });
    LeanRng rng{ 2024 };
    int mismatches = 0, failures = 0, variants = 0;
    for (int i = 0; i < sc(300, 60); ++i, ++variants) {
        std::vector<uint8_t> damaged = small;
        if (i % 3 == 0) damaged.resize(14 + rng.below(static_cast<uint32_t>(small.size() - 14)));   // cut off
        else {
            for (uint32_t k = 0, n = 1 + rng.below(3); k < n; ++k)
                damaged[22 + rng.below(static_cast<uint32_t>(small.size() - 22))] = static_cast<uint8_t>(rng.below(256));
        }
        bool fine = false;
        if (!lean_matches_reference(damaged, 0, &fine) || !lean_matches_reference(damaged, 2)) ++mismatches;
        if (!fine) ++failures;
    }
    check(mismatches == 0, ("lean inspection: " + std::to_string(variants) + " damaged copies identical (" +
        std::to_string(failures) + " refused)").c_str());
    // Named damage: a data byte without running status, a status byte inside a message, an overlong number,
    // an unsupported system message, a track ending after a delta time.
    const std::vector<std::vector<uint8_t>> bodies = { { 0, 60, 64, 0, 0xFF, 0x2F, 0 },
        { 0, 0x90, 60, 0x90, 0, 0xFF, 0x2F, 0 }, { 0x81, 0x81, 0x81, 0x81, 0x01, 0x90, 60, 64 },
        { 0, 0xF4, 0, 0xFF, 0x2F, 0 }, { 0, 0x90, 60, 64, 0x83 } };
    for (const std::vector<uint8_t>& body : bodies)
        check(lean_matches_reference(join({ smf_header(1), track_chunk(body) }), 0),
            "lean inspection: a named damage gives the same outcome");
}

// ---- the vector note-run paths give exactly the scalar results ----
#if MIDIBN_VECTOR_PATHS
// The kernels' contract, byte by byte (note_run.h): note events only, each starting at most 25 bytes into a block of
// 32 readable bytes, a new block at the first event past that.
size_t reference_note_run(const uint8_t* p, size_t size, uint8_t& running, size_t maxEvents,
    std::vector<midibn::simd::NoteRunEvent>& out, midibn::simd::NoteScanTotals& t, uint8_t* lanes, int64_t* noteLanes)
{
    size_t q = 0, block = 0;
    uint8_t run = running;
    if (size < 32) return 0;
    while (out.size() < maxEvents) {
        if (q - block > 25) { block = q; if (size - block < 32) break; }
        size_t at = q;
        uint32_t delta = 0;
        int dl = 0;
        for (; dl < 4; ++dl) { const uint8_t b = p[at++]; delta = (delta << 7) | (b & 0x7Fu); if (!(b & 0x80)) break; }
        if (dl == 4) break;
        uint8_t status = run;
        if (p[at] >= 0x80) status = p[at++];
        if ((status & 0xE0) != 0x80 || p[at] >= 0x80 || p[at + 1] >= 0x80) break;
        out.push_back({ delta, static_cast<uint32_t>(status) | (uint32_t(p[at]) << 8) | (uint32_t(p[at + 1]) << 16) });
        if ((status >> 4) == 9 && p[at + 1] != 0) {
            ++t.note_ons;
            if (!lanes[status & 15]) { lanes[status & 15] = 1; ++t.lanes; ++noteLanes[status & 15]; }
        }
        ++t.events;
        run = status;
        q = at + 2;
    }
    running = run;
    return q;
}

// Mostly note events (deltas of 1 to 5 bytes, written-out and running status), with other events and bad bytes mixed in.
std::vector<uint8_t> note_run_bytes(LeanRng& rng, size_t events)
{
    std::vector<uint8_t> b;
    for (size_t i = 0; i < events; ++i) {
        const uint32_t dl = rng.below(20) == 0 ? 1 + rng.below(5) : 1 + (rng.below(4) == 0);
        for (uint32_t k = 1; k < dl; ++k) b.push_back(static_cast<uint8_t>(0x80 | rng.below(128)));
        b.push_back(static_cast<uint8_t>(rng.below(5) == 0 ? rng.below(128) : 0));
        const uint32_t kind = rng.below(100);
        if (kind < 40) {}   // running status
        else if (kind < 92) b.push_back(static_cast<uint8_t>(0x80 + rng.below(32)));
        else if (kind < 96) b.push_back(static_cast<uint8_t>(0xA0 + rng.below(0x50)));
        else b.push_back(static_cast<uint8_t>(0xF0 + rng.below(16)));
        b.push_back(static_cast<uint8_t>(rng.below(60) == 0 ? 0x80 + rng.below(128) : rng.below(128)));
        b.push_back(static_cast<uint8_t>(rng.below(6) == 0 ? 0 : rng.below(60) == 0 ? 0x80 + rng.below(128) : rng.below(128)));
    }
    return b;
}

int g_fakeXcrCalls = 0;
uint64_t g_fakeXcr = 0;
uint64_t fake_xcr0() { ++g_fakeXcrCalls; return g_fakeXcr; }

void test_vector_note_runs()
{
    using namespace midibn;
    const bool vectorWasOn = simd::kernels().scan != nullptr;   // MIDIBN_SCALAR=1 must stay in force for the later tests
    {   // The selection rule on fake CPUID values.
        const uint32_t osx = 1u << 27, avx = 1u << 28, avx2 = 1u << 5;
        struct Case { uint32_t leaf, ecx, ebx; uint64_t xcr; bool want, xcrRead; };
        const Case cases[] = {
            { 7, osx | avx, avx2, 7, true, true },    { 7, osx | avx, avx2, 6, true, true },
            { 13, osx | avx, avx2, 0xE7, true, true }, { 7, osx | avx, avx2, 2, false, true },
            { 7, osx | avx, avx2, 4, false, true },   { 7, osx | avx, avx2, 0, false, true },
            { 7, osx | avx, 0, 7, false, true },      { 7, osx | avx, ~avx2, 7, false, true },
            { 6, osx | avx, avx2, 7, false, false },  { 0, osx | avx, avx2, 7, false, false },
            { 7, avx, avx2, 7, false, false },        { 7, osx, avx2, 7, false, false },
            { 7, 0, avx2, 7, false, false },
        };
        int wrong = 0;
        for (const Case& c : cases) {
            g_fakeXcrCalls = 0;
            g_fakeXcr = c.xcr;
            const bool got = simd::avx2_from_cpu_bits(c.leaf, c.ecx, c.ebx, fake_xcr0);
            if (got != c.want || (g_fakeXcrCalls != 0) != c.xcrRead) ++wrong;
        }
        check(wrong == 0, "vector note runs: the CPU selection rule on fake CPUID values (" + std::to_string(wrong) + " wrong)");
    }
    if (simd::avx2_supported()) {
        LeanRng rng{ 77 };
        int mismatches = 0, events = 0;
        for (int i = 0; i < 4000; ++i) {
            const std::vector<uint8_t> bytes = note_run_bytes(rng, 1 + rng.below(i < 2000 ? 12 : 200));
            const size_t size = rng.below(3) == 0 ? rng.below(static_cast<uint32_t>(bytes.size()) + 1) : bytes.size();
            const size_t maxEvents = rng.below(4) == 0 ? 1 + rng.below(8) : 256;
            const uint8_t running = static_cast<uint8_t>(rng.below(3) == 0 ? 0 : 0x80 + rng.below(0x70));
            std::vector<simd::NoteRunEvent> want;
            simd::NoteScanTotals wantTotals, gotTotals;
            uint8_t wantLanes[16] = {}, gotLanes[16] = {};
            int64_t wantNote[16] = {}, gotNote[16] = {};
            uint8_t wantRun = running, parseRun = running, scanRun = running;
            const size_t wantUsed = reference_note_run(bytes.data(), size, wantRun, maxEvents, want, wantTotals, wantLanes, wantNote);
            simd::NoteRunEvent got[256];
            size_t produced = 0;
            const size_t parseUsed = simd::parse_note_run_avx2(bytes.data(), size, parseRun, maxEvents, got, produced);
            const size_t scanUsed = simd::scan_note_run_avx2(bytes.data(), size, scanRun, static_cast<int64_t>(maxEvents),
                gotTotals, gotLanes, gotNote);
            bool same = parseUsed == wantUsed && scanUsed == wantUsed && produced == want.size() && parseRun == wantRun &&
                scanRun == wantRun && gotTotals.events == wantTotals.events && gotTotals.note_ons == wantTotals.note_ons &&
                gotTotals.lanes == wantTotals.lanes && std::memcmp(gotLanes, wantLanes, 16) == 0 &&
                std::memcmp(gotNote, wantNote, sizeof gotNote) == 0;
            for (size_t k = 0; same && k < produced; ++k)
                same = got[k].delta == want[k].delta && got[k].packed == want[k].packed;
            if (!same) ++mismatches;
            events += static_cast<int>(want.size());
        }
        check(mismatches == 0 && events > 5000, "vector note runs: the AVX2 kernels match the byte-by-byte reference (" + std::to_string(mismatches) + " mismatches, " +
            std::to_string(events) + " events)");
    }
    // Whole loads and inspections, vector paths on and off: the same songs, reports, errors and counts.
    std::vector<std::vector<uint8_t>> files = { long_track_file(250000, 0), long_track_file(250000, 120000),
        parallel_test_file(6, 40000), merge_test_file(9, 30000),
        join({ smf_header(3), track_chunk(lean_varied_track(21, 20000, 3)), track_chunk(lean_varied_track(22, 20000, 40)),
            track_chunk(lean_varied_track(23, 4000, 90)) }) };
    LeanRng rng{ 4242 };
    for (int i = 0; i < 60; ++i) {   // note-run tracks, cut off or damaged
        std::vector<uint8_t> body = note_run_bytes(rng, 3000);
        std::vector<uint8_t> file = join({ smf_header(1), track_chunk(body) });
        if (i % 2 == 0) file.resize(14 + rng.below(static_cast<uint32_t>(file.size() - 14)));
        files.push_back(file);
    }
    int songMismatches = 0, countMismatches = 0;
    for (const std::vector<uint8_t>& file : files) {
        for (int threads : { 0, 8 }) {
            ParallelRun runs[2];
            InspectRun inspections[2];
            for (int vector = 0; vector < 2; ++vector) {
                simd::set_vector_paths(vector != 0);
                TestThreads pool(8);
                runs[vector] = parallel_load(file, threads ? &pool : nullptr, threads, 0);
                MemoryByteSource source(file);
                RecordingMonitor monitor;
                TestThreads scanPool(8);
                LoadOptions options;
                options.threads = threads ? &scanPool : nullptr;
                options.parse_threads = threads;
                options.parse_window_bytes = 4 << 20;
                InspectRun& run = inspections[vector];
                run.ok = preflight_scan(source, run.counts, run.error, &monitor, &options);
                run.calls = monitor.calls;
            }
            if (runs[0].ok != runs[1].ok || runs[0].error.message != runs[1].error.message || runs[0].calls != runs[1].calls ||
                (runs[0].ok && !same_song(*runs[0].song, *runs[1].song)))
                ++songMismatches;
            if (inspections[0].ok != inspections[1].ok || inspections[0].error.message != inspections[1].error.message ||
                inspections[0].calls != inspections[1].calls || !same_counts(inspections[0].counts, inspections[1].counts))
                ++countMismatches;
        }
    }
    simd::set_vector_paths(vectorWasOn);
    check(songMismatches == 0, "vector note runs: " + std::to_string(files.size()) +
        " files load identically with the vector path on and off (" + simd::kernels().name + ")");
    check(countMismatches == 0, "vector note runs: the inspection counts are identical with the vector path on and off");
}
#else
void test_vector_note_runs() {}
#endif

// P21-386MARK (project decision of 12-13: a DOS prompt "stalling on a blinking cursor" for minutes shows that "screen-change detection" is "not a
// reliable method to catch stalling"; the last three-VM run's 386 ran these tests from 21:36:50 to 21:48:18 guest time with no output and the
// host could not tell progress from a hang): when MIDIBN_UNIT_MARKS names a file (the VM batch: A:\AUTO.TXT), each test appends a mark to it
// at its start ("unit test_x start limit 900 s"), every 30 s while it runs ("... running 60 s limit 900 s") and at its end ("... done 226 s");
// a test still running after its limit is reported ("... OVER LIMIT ... ended by the watchdog") and the program ends (exit code 3), so the
// VM batch goes on (386auto.ps1 reads the marks). Without the variable nothing is written and no thread is started (host runs unchanged).
static const char* g_unit_marks = nullptr;
static void unit_mark(const std::string& line)
{
    if (!g_unit_marks) return;
    std::FILE* f = std::fopen(g_unit_marks, "a");
    if (!f) return;
    std::fputs((line + "\n").c_str(), f);
    std::fclose(f);
}
#ifdef _WIN32
// P21-9XREL3: the watchdog ends the program as the player's FM watchdog does (TerminateProcess), since std::_Exit imports
// msvcrt!_exit, which is not proven on Windows 95 (check-package-9x.ps1). Declared here to keep windows.h out of this file.
extern "C" __declspec(dllimport) void* __stdcall GetCurrentProcess(void);
extern "C" __declspec(dllimport) int __stdcall TerminateProcess(void* process, unsigned int exit_code);
// P21-9XONE2: a crash inside a test is reported (SetUnhandledExceptionFilter and GlobalMemoryStatus are on win95-imports-proven.txt).
// The layouts are Windows' own (EXCEPTION_RECORD and EXCEPTION_POINTERS, first members only). Where windows.h is already in (the 9x
// build has it through other headers) its own declarations are used, since a second declaration of a C function conflicts.
struct UnitExceptionRecord { unsigned long code; unsigned long flags; UnitExceptionRecord* next; void* address; };
struct UnitExceptionPointers { UnitExceptionRecord* record; void* context; };
#if defined(MIDIBN_WIN98_BUILD)
#include <windows.h>   // already in there (through other headers); this only names it
#define UNIT_SET_CRASH_FILTER(f) SetUnhandledExceptionFilter(reinterpret_cast<LPTOP_LEVEL_EXCEPTION_FILTER>(reinterpret_cast<void*>(f)))
static inline size_t unit_total_memory() { MEMORYSTATUS m{}; m.dwLength = sizeof m; GlobalMemoryStatus(&m); return m.dwTotalPhys; }
#else
extern "C" __declspec(dllimport) void* __stdcall SetUnhandledExceptionFilter(void* filter);
struct UnitMemoryStatus { unsigned long length, load; size_t total_phys, avail_phys, total_page, avail_page, total_virtual, avail_virtual; };
extern "C" __declspec(dllimport) void __stdcall GlobalMemoryStatus(UnitMemoryStatus* status);
#define UNIT_SET_CRASH_FILTER(f) SetUnhandledExceptionFilter(reinterpret_cast<void*>(f))
static inline size_t unit_total_memory() { UnitMemoryStatus m{}; m.length = sizeof m; GlobalMemoryStatus(&m); return m.total_phys; }
#endif
#endif

// P21-9XONE2: on the 486 test machine (Windows 95, 32 MB) the program stopped inside test_lean_inspection with exit code 1 or more and
// no text in its output (VM run 9xrel3vm, 12-14): the reason went to the screen only. Now an uncaught C++ exception (out of memory
// included) or a processor exception prints "FAIL unit tests: ended early inside <test> after N s: <reason>" to the output and the
// marks file, and the program ends (exit code 4). No memory is allocated on the way (fixed buffers), since the likely cause is
// running out of it.
static const char* g_unit_current = "start-up";
static std::chrono::steady_clock::time_point g_unit_current_t0 = std::chrono::steady_clock::now();
static void unit_end_early(const char* reason)
{
    static std::atomic<int> entered{ 0 };
    if (entered.fetch_add(1) == 0) {
        char line[512];
        const long long s = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_unit_current_t0).count());
        std::snprintf(line, sizeof line, "FAIL unit tests: ended early inside %s after %lld s: %s", g_unit_current, s, reason);
        std::printf("%s\n", line);
        std::fflush(stdout);
        if (g_unit_marks) {
            if (std::FILE* f = std::fopen(g_unit_marks, "a")) { std::fputs(line, f); std::fputs("\n", f); std::fclose(f); }
        }
    }
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), 4);
#else
    std::_Exit(4);
#endif
}
static void unit_on_terminate()
{
    const char* reason = "std::terminate called with no exception";
    char text[320];
    if (std::exception_ptr e = std::current_exception()) {
        try { std::rethrow_exception(e); }
        catch (const std::bad_alloc&) { reason = "out of memory (std::bad_alloc)"; }
        catch (const std::exception& x) { std::snprintf(text, sizeof text, "uncaught exception: %s", x.what()); reason = text; }
        catch (...) { reason = "uncaught exception of an unknown type"; }
    }
    unit_end_early(reason);
}
#ifdef _WIN32
static long __stdcall unit_on_crash(UnitExceptionPointers* p)
{
    const unsigned long code = p && p->record ? p->record->code : 0;
    const char* what = code == 0xC0000005ul ? "access violation" : code == 0xC00000FDul ? "stack overflow" :
        code == 0xC000001Dul ? "illegal instruction" : code == 0xC0000094ul ? "integer division by zero" : "processor exception";
    char text[160];
    std::snprintf(text, sizeof text, "%s (exception code 0x%08lX at %p)", what, code, p && p->record ? p->record->address : nullptr);
    unit_end_early(text);
    return 1;   // EXCEPTION_EXECUTE_HANDLER (not reached)
}
#endif

// P21-9XONE2: test_lean_inspection peaks at 116.5 MB of private memory at full size (Windows 10, the 9x program), and the 486 test
// machine has 32 MB. On a PC with less than 64 MB of memory (the Pentium test machine has 128 MB and passed at full size) it runs at
// the 386's scale (1/16 of its events, 60 of the 300 damaged variants, the parse window 1/16), every check the same; the other
// tests stay full size there (their peaks: 40.9 MB at most, and they passed on the 486). MIDIBN_TEST_SMALL_MEMORY forces it on any PC.
// P21-9XONE4: test_parallel_parse too (it was the highest remaining peak there, 25.1 MB at full size in the P21-9XONE3 run): at the
// 386's scale (1/16 of the notes and of the parse window), every check the same, as on a 386.
// P21-9XONE6: test_split_long_track too (exact peak +33.1 MB to 44.4 MB at full size, memprobe5): its sc()/minParts scaling, every check the same.
static const char* g_small_memory = nullptr;
static char g_small_memory_text[96];
bool small_memory() { return g_small_memory != nullptr; }
struct UnitStep {
    std::string name;
    int limit_s = 0;
    int failures0 = 0;
    std::chrono::steady_clock::time_point t0;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;
    std::thread ticker;
    int seconds() const { return static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count()); }
    void begin(const char* n, int limit)
    {
        if (!g_unit_marks) return;
        name = n; limit_s = limit; failures0 = g_failures; stop = false; t0 = std::chrono::steady_clock::now();
        unit_mark("unit " + name + " start limit " + std::to_string(limit_s) + " s");
        ticker = std::thread([this] { watch(); });
    }
    void watch()
    {
        std::unique_lock<std::mutex> lock(mutex);
        int next_mark = 30;
        while (!stop) {
            wake.wait_for(lock, std::chrono::seconds(5));
            if (stop) break;
            const int s = seconds();
            if (s > limit_s) {
                unit_mark("unit " + name + " OVER LIMIT " + std::to_string(s) + " s ended by the watchdog");
                std::printf("FAIL unit test %s: still running after %d s, over its limit of %d s: ended by the watchdog (P21-386MARK)\n", name.c_str(), s, limit_s);
                std::fflush(stdout);
#ifdef _WIN32
                TerminateProcess(GetCurrentProcess(), 3);
#else
                std::_Exit(3);
#endif
            }
            if (s >= next_mark) {
                unit_mark("unit " + name + " running " + std::to_string(s) + " s limit " + std::to_string(limit_s) + " s");
                next_mark = s + 30;
            }
        }
    }
    void halt()
    {
        if (!ticker.joinable()) return;
        { std::lock_guard<std::mutex> lock(mutex); stop = true; }
        wake.notify_all();
        ticker.join();
    }
    void end()
    {
        if (!ticker.joinable()) return;
        halt();
        const int s = seconds();
        const int failed = g_failures - failures0;
        if (failed > 0) unit_mark("unit " + name + " FAIL " + std::to_string(s) + " s " + std::to_string(failed) + " checks failed");
        else if (s > limit_s) unit_mark("unit " + name + " OVER LIMIT " + std::to_string(s) + " s finished late");
        else unit_mark("unit " + name + " done " + std::to_string(s) + " s");
    }
    ~UnitStep() { halt(); }
};

// P21-386MARK: each scaled test says its own scale (the one line for all said 1/16 for every test, but the tests scale differently).
// The numbers come from the same functions the tests use (sc, sc_part, parse_window_bytes), so the line cannot drift from the test.
static std::string scale_text(const std::string& test)
{
    const std::string L = std::to_string(g_light);
    const auto of = [](int a, int b) { return std::to_string(a) + " of " + std::to_string(b); };
    const std::string window_size = of(static_cast<int>(parse_window_bytes()), 4 << 20) + " bytes";
    const std::string window = "parse window " + window_size;
    if (test == "test_parallel_parse") return "1/" + L + " of the notes (" + of(sc(40000), 40000) + ") and of the parse window (" + window_size + ")";
    if (test == "test_split_long_track")
        return "1/" + L + " of the notes (" + of(sc(250000), 250000) + "), the damage position in proportion, " + window + ", at least 4 parts asked for instead of 20";
    if (test == "test_parallel_merge")
        return "1/8 of the main file (size " + of(sc_part(9000, 8), 9000) + "), a quarter-size file (" + of(sc_part(9000, 4), 9000) + ") for the segment-release check, the wall test 1/8 (" +
               of(sc_part(6000, 8), 6000) + "), the plain file 1/" + L + " (" + of(sc(30000), 30000) + " notes), " + window;
    if (test == "test_rec16")
        return "half the events in the long-gap songs (" + of(g_light > 1 ? 3000 : 6000, 6000) + "), the probe step 150 instead of 397 (the same number of probes); the segment checks are full size";
    if (test == "test_rec14_seek")
        return "half the events (" + of(sc_part(7000, 2), 7000) + "), a tempo change every " + std::to_string(sc_part(500, 2)) + " events instead of 500, " + of(sc(20000, 2000), 20000) + " random seeks";
    if (test == "test_lean_inspection")
        return "1/" + L + " of the events (tracks " + of(sc(30000, 2000), 30000) + ", files " + of(sc(40000), 40000) + " and " + of(sc(30000), 30000) + "), " + of(sc(300, 60), 300) + " damaged variants, the SysEx-heavy file " + of(sc(4000, 1000), 4000) + " events, " + window;
    if (test == "test_fast_pending_queue") return "1/" + L + " of the random queues (" + of(sc(400), 400) + " seeds in each of the three set-ups)";
    return "1/" + L + " of the file and loop sizes";
}

int main()
{
    using namespace midibn;
    const auto main_t0 = std::chrono::steady_clock::now();
    // P21-386FRZ2: per-test timing (the Windows 95 386 spent about 65 emulated minutes here, 9xsse2vm2, and nothing said where)
    // P21-386FRZ5: the slow processor (a 386, or no maths chip) or MIDIBN_SELFTEST_SCALE set: the seven heavy tests are scaled (see g_light)
    const char* slow_reason = nullptr;
#ifdef MIDIBN_WIN98_BUILD
    if (w98_cpu_family() == 3) slow_reason = "processor class 3: a 386";
    else if (w98_cpu_nofpu()) slow_reason = "no maths chip";
#endif
    if (!slow_reason && std::getenv("MIDIBN_SELFTEST_SCALE")) slow_reason = "forced by MIDIBN_SELFTEST_SCALE";
    if (slow_reason) { g_light = 16; g_light_reason = slow_reason; }
    // P21-9XONE2: crashes are reported (unit_end_early); a PC with less than 64 MB of memory runs test_lean_inspection scaled.
    std::set_terminate(unit_on_terminate);
#ifdef _WIN32
    UNIT_SET_CRASH_FILTER(&unit_on_crash);
#endif
#if defined(MIDIBN_WIN98_BUILD) && defined(_WIN32)
    {
        const size_t total = unit_total_memory();
        const unsigned long mb = static_cast<unsigned long>(total >> 20);
        if (total > 0 && total < (size_t(64) << 20)) {
            std::snprintf(g_small_memory_text, sizeof g_small_memory_text, "small memory: %lu MB, under 64 MB", mb);
            g_small_memory = g_small_memory_text;
        }
    }
#endif
    if (!g_small_memory && std::getenv("MIDIBN_TEST_SMALL_MEMORY")) g_small_memory = "small memory, forced by MIDIBN_TEST_SMALL_MEMORY";
    // P21-386MARK: marks for the VM batch (see UnitStep); limits are my own judgement: 300 s, the heavy tests 900 s (the slowest test of the
    // three-VM run 386frzvm2, a 486 guest, took 307 s: lean_inspection)
    g_unit_marks = std::getenv("MIDIBN_UNIT_MARKS");
    if (g_unit_marks && !*g_unit_marks) g_unit_marks = nullptr;
    const auto timed = [](const char* name, void (*fn)(), bool heavy = false) {
        const int light0 = g_light;
        const char* reason0 = g_light_reason;
        if (g_small_memory && g_light == 1 && (std::strcmp(name, "test_lean_inspection") == 0 || std::strcmp(name, "test_parallel_parse") == 0 || std::strcmp(name, "test_split_long_track") == 0)) { g_light = 16; g_light_reason = g_small_memory; }
        if (heavy && g_light > 1)
            std::printf("%s: scaled for this %s (%s): %s; every check the same\n", name, light0 > 1 ? "processor" : "PC's memory", g_light_reason, scale_text(name).c_str());
        g_unit_current = name;
        g_unit_current_t0 = std::chrono::steady_clock::now();
        UnitStep step;
        step.begin(name, heavy ? 900 : 300);
        const auto t0 = std::chrono::steady_clock::now();
        fn();
        step.end();
        std::printf("timing: %s %lld ms%s\n", name, static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()), heavy && g_light > 1 ? " (scaled)" : "");
        std::fflush(stdout);
        g_light = light0;
        g_light_reason = reason0;
    };

    timed("test_time_map", test_time_map);
    timed("test_shared_live_view", test_shared_live_view);
    timed("test_parallel_parse", test_parallel_parse, true);
    timed("test_split_long_track", test_split_long_track, true);
    timed("test_parallel_merge", test_parallel_merge, true);
    timed("test_rec16", test_rec16, true);
    timed("test_rec14_seek", test_rec14_seek, true);
    timed("test_merge_without_minimum", test_merge_without_minimum);
    timed("test_lenient_loading", test_lenient_loading);
    timed("test_parallel_inspection", test_parallel_inspection);
    timed("test_lean_inspection", test_lean_inspection, true);
    timed("test_vector_note_runs", test_vector_note_runs);
    timed("test_fast_pending_queue", test_fast_pending_queue, true);
    timed("test_usb_midi_packets", test_usb_midi_packets);
    UnitStep rest;   // P21-386MARK: the checks after the timed tests
    g_unit_current = "other_checks";
    g_unit_current_t0 = std::chrono::steady_clock::now();
    rest.begin("other_checks", 300);

    // SHA-256 known answers (FIPS 180-4 examples).
    check(sha("") == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855", "sha256 empty");
    check(sha("abc") == "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD", "sha256 abc");
    check(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1", "sha256 two blocks");
    {
        Sha256 h;
        std::string chunk(1000, 'a');
        for (int i = 0; i < 1000; ++i) h.update(chunk);
        check(h.hex_digest() == "CDC76E5C9914FB9281A1C7E284D73E67F1809A48A497200E046D39CCC7112CD0", "sha256 million a");
    }

    // System.Decimal behaviour that v1 relies on.
    NetDecimal third = decimal_divide(decimal_multiply(1, 2), 6);
    check(decimal_to_string(third) == "0.3333333333333333333333333333", "1/3 has 28 digits");
    NetDecimal sum = decimal_add(decimal_add(third, third), third);
    check(decimal_to_string(sum) == "0.9999999999999999999999999999", "three thirds stay below 1");
    NetDecimal half = decimal_add(sum, decimal_divide(decimal_multiply(1, 3), 6));
    int64_t rounded = 0;
    check(decimal_round_away_to_int64(half, rounded) && rounded == 1, "1.4999... rounds to 1");
    check(decimal_to_string(decimal_divide(decimal_multiply(10, 1), 3)) == "3.3333333333333333333333333333",
        "10/3 uses 29 significant digits");
    check(decimal_to_string(decimal_divide(decimal_multiply(80, 1), 3)) == "26.666666666666666666666666667",
        "80/3 rounds half-even at scale 27");
    check(decimal_to_string(decimal_divide(decimal_multiply(1, 1), 8)) == "0.125", "1/8 exact");
    NetDecimal exactHalf = decimal_divide(decimal_multiply(3, 1), 2);
    check(decimal_round_away_to_int64(exactHalf, rounded) && rounded == 2, "1.5 rounds away from zero");

    // Exact integer tempo clock (DD-020).
    {
        std::vector<TempoRecord> none;
        TempoClock plain(none, 480);
        int64_t us = 0;
        check(plain.time_at(0, us) && us == 0 && plain.time_at(1, us) && us == 1042 && plain.time_at(480, us) && us == 500000,
            "default tempo: 1 tick of 480 is 1,041.67 us, rounded to 1,042");
        std::vector<TempoRecord> halves = { TempoRecord{ 0, 2, 0, 0 } };
        TempoClock tie(halves, 4);
        check(tie.time_at(1, us) && us == 1 && tie.time_at(3, us) && us == 2, "an exact half microsecond rounds up");
        std::vector<TempoRecord> thirds = { TempoRecord{ 0, 1, 0, 0 }, TempoRecord{ 1, 2, 0, 0 }, TempoRecord{ 2, 3, 0, 0 } };
        TempoClock thirdsClock(thirds, 6);  // 1/6 + 2/6 + 3/6 ... exact sum is 1.0 after 3 ticks: 1/6+2/6+3/6
        check(thirdsClock.time_at(3, us) && us == 1, "sum of sixths is exact (no 0.999... noise)");
        std::vector<TempoRecord> big = { TempoRecord{ 0, 16777215, 0, 0 } };
        TempoClock overflow(big, 1);
        check(!overflow.time_at(INT64_MAX, us), "a time beyond Int64 is reported");
    }

    // DD-056: a clock asked for many ticks in a row (the loader's merge) gives the same microseconds as a clock asked
    // for each tick alone (one long step from the start of the tempo segment), with ascending ticks, repeated ticks,
    // jumps over several tempo changes, huge steps, and a tick that goes back inside the current segment.
    {
        uint64_t state = 0x2545F4914F6CDD1Dull;
        auto next = [&state]() {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return state >> 33;
        };
        int mismatches = 0, queries = 0;
        for (int round = 0; round < 300; ++round) {
            const int ppqn = round % 7 == 0 ? 1 : static_cast<int>(1 + next() % 32767);
            std::vector<TempoRecord> changes;
            int64_t at = static_cast<int64_t>(next() % 50);
            for (int c = 0, count = static_cast<int>(next() % 25); c < count; ++c) {
                changes.push_back(TempoRecord{ at, static_cast<int32_t>(1 + next() % 16777215), 0, c });
                at += static_cast<int64_t>(next() % (round % 3 == 0 ? 3000000 : 5000));
            }
            TempoClock steady(changes, ppqn);
            int64_t tick = 0, floorTick = 0, top = 0;
            for (int q = 0; q < 400; ++q) {
                const uint64_t pick = next() % 20;
                if (pick == 0) tick += static_cast<int64_t>(next() % 2000000000ull) * 997;            // a huge step
                else if (pick < 4) tick += static_cast<int64_t>(next() % 100000);
                else if (pick < 8) { /* the same tick again */ }
                else tick += static_cast<int64_t>(next() % 40);
                int64_t asked = tick;
                // A tick that goes back may lie before an earlier query but never before a tempo change already passed.
                if (pick == 19 && top > floorTick) asked = floorTick + static_cast<int64_t>(next() % static_cast<uint64_t>(top - floorTick + 1));
                int64_t a = 0, b = 0;
                TempoClock alone(changes, ppqn);
                const bool okSteady = steady.time_at(asked, a);
                const bool okAlone = alone.time_at(asked, b);
                ++queries;
                if (okSteady != okAlone || (okSteady && a != b)) ++mismatches;
                if (asked > top) top = asked;
                for (size_t c = 0; c < changes.size(); ++c)
                    if (changes[c].tick <= top && changes[c].tick > floorTick) floorTick = changes[c].tick;
            }
        }
        check(mismatches == 0 && queries == 120000, "a clock asked many ticks in a row equals a clock asked each tick alone");
    }

    // The stored event: short messages and SysEx of any length read back as written.
    {
        EventStore store;
        TimedRecord note = {};
        note.tick = 5;
        note.micros = 7;
        note.packed = 0x90u | (60u << 8) | (100u << 16);
        note.track = 3;
        note.metadata = RecordMessage::make_metadata(EventKind::NoteOn, 0, 3, false, false);
        store.records.append(note);
        TimedRecord shortSysex = note;
        shortSysex.packed = 0xF0u | (0xF7u << 8);
        shortSysex.metadata = RecordMessage::make_metadata(EventKind::SystemExclusive, -1, 2, false, false);
        store.records.append(shortSysex);
        const uint8_t bytes[5] = { 0xF0, 1, 2, 3, 0xF7 };
        store.payloads.append(bytes, 5);
        TimedRecord longSysex = note;
        longSysex.metadata = RecordMessage::make_metadata(EventKind::SystemExclusive, -1, 0, true, true);
        store.records.append_long(longSysex, 5);
        EventRecord a = store.records[0], b = store.records[1], c = store.records[2];
        check(a.status == 0x90 && a.payload_length == 3 && a.channel() == 0 && a.kind() == EventKind::NoteOn && a.track == 3 &&
            a.payload_offset == -1 && store.data_byte(0, 1) == 60, "note record decodes");
        check(b.status == 0xF0 && b.payload_length == 2 && b.packed == (0xF0u | (0xF7u << 8)) && b.channel() == -1,
            "short SysEx keeps its bytes inline");
        check(c.status == 0xF7 && c.payload_length == 5 && c.payload_offset == 0 && c.packed == 0 && store.data_byte(2, 4) == 0xF7,
            "long SysEx finds its payload through the table");
    }
    // Record layout and segment arithmetic.
    check(sizeof(midibn::RecordGroup) == midibn::kStoredEventBytes * midibn::RecordGroup::kSize, "stored event size");
    RecordSegments records;
    for (int i = 0; i < 5000; ++i) {
        TimedRecord r = {};
        r.tick = i;
        records.append(r);
    }
    check(records.count() == 5000 && records.tick_at(4097) == 4097 && records.segment_count() == 3, "record segments");
    {
        // Segments across two 1.5 MB blocks, trimmed; then the loader's merge hand-over: a second list takes over the
        // first one's memory and refills consumed segments while the rest of the first list stays readable.
        const int64_t n = int64_t(RecordSegments::kSegmentCapacity) * RecordSegments::kGroupSegments + 5000;
        RecordSegments source;
        for (int64_t i = 0; i < n; ++i) {
            TimedRecord r = {};
            r.tick = i;
            source.append(r);
        }
        source.trim_last_segment();
        bool same = true;
        for (int64_t i = 0; i < n; ++i)
            if (source.tick_at(i) != i) same = false;
        RecordSegments store;
        store.reserve_reuse(source.full_segment_count());
        source.hand_blocks_to(store);
        bool sourceIntact = true;
        for (int64_t i = 0; i < n; ++i) {
            if (source.tick_at(i) != i) sourceIntact = false;
            TimedRecord r = rec_timed(source, i);
            r.tick = -i;   // (falling ticks: every segment of `store` is wide)
            store.append(r);
            source.pass_on_consumed_through(i, store);
        }
        store.trim_last_segment();
        bool copied = true;
        for (int64_t i = 0; i < n; ++i)
            if (store.tick_at(i) != -i) copied = false;
        const size_t segments = static_cast<size_t>((n + RecordSegments::kSegmentCapacity - 1) / RecordSegments::kSegmentCapacity);
        check(same && sourceIntact && copied && source.segment_count() == segments && store.segment_count() == segments &&
            source.full_segment_count() == segments - 1,"record segments: blocks, trimming and the merge hand-over keep every record");
    }
    {
        // release_spare moving records (review P3-2): two lists of 34 full segments each (a block of 1 segment, then
        // one of 33) hand their blocks to a store. All of list A and the first two segments of list B are consumed;
        // the store fills one segment, which lands in A's 33-segment block. Freeing that block means moving the
        // store's segment into the one spare segment of B's big block, which stays (B still reads the rest of it).
        const int64_t perList = int64_t(RecordSegments::kSegmentCapacity) * (1 + RecordSegments::kGroupSegments);
        auto record = [](int list, int64_t i) {
            TimedRecord r = {};
            r.tick = i;
            r.micros = i * 3 + list;
            const TimedRecord message = rec16_record(0, 0, static_cast<uint32_t>(i ^ 0x5A5A5A));
            r.packed = message.packed;
            r.track = static_cast<uint16_t>(list);
            r.metadata = message.metadata;
            return r;
        };
        auto same_record = [](const RecordSegments& list, int64_t i, const TimedRecord& y) { return rec16_same_at(list, i, y); };
        RecordSegments listA, listB, store;
        for (int64_t i = 0; i < perList; ++i) { listA.append(record(1, i)); listB.append(record(2, i)); }
        listA.trim_last_segment();
        listB.trim_last_segment();
        store.reserve_reuse(listA.full_segment_count() + listB.full_segment_count());
        listA.hand_blocks_to(store);
        listB.hand_blocks_to(store);
        for (int64_t i = 0; i < perList; ++i) listA.pass_on_consumed_through(i, store);
        const int64_t fill = RecordSegments::kSegmentCapacity;
        for (int64_t i = 0; i < fill; ++i) store.append(record(3, i));   // takes A's last segment (big block)
        const void* const target = listB.segment_memory(RecordSegments::kSegmentCapacity);   // B's second segment: big block
        for (int64_t i = 0; i < 2 * RecordSegments::kSegmentCapacity; ++i) listB.pass_on_consumed_through(i, store);
        const void* const before = store.segment_memory(0);
        const int64_t freed = store.release_spare();
        bool storeIntact = true;
        for (int64_t i = 0; i < fill; ++i)
            if (!same_record(store, i, record(3, i))) storeIntact = false;
        bool restOfB = true;
        for (int64_t i = 2 * RecordSegments::kSegmentCapacity; i < perList; ++i)
            if (!same_record(listB, i, record(2, i))) restOfB = false;
        check(freed == 1 + RecordSegments::kGroupSegments + 1 && before != store.segment_memory(0) && store.segment_memory(0) == target,
            "record segments: release_spare moves the store's records out of a block it frees");
        check(storeIntact && restOfB && store.count() == fill,
            "record segments: release_spare keeps every moved record and the rest of an unfinished list");
    }
    PayloadSegments payloads;
    std::string big(1024 * 1024 + 10, 'x');
    big[1024 * 1024] = 'y';
    payloads.append(reinterpret_cast<const uint8_t*>(big.data()), big.size());
    check(payloads.length() == static_cast<int64_t>(big.size()) && payloads.at(1024 * 1024) == 'y', "payload segments");

    // Decimal hardening (Milestone 2): .NET bit patterns, not just values.
    NetDecimal halfOnly = decimal_divide(decimal_multiply(1, 1), 2);
    check(halfOnly.lo == 5 && halfOnly.scale == 1, "1/2 is 5 at scale 1 (no trailing zeros)");
    NetDecimal maxValue;
    maxValue.lo = maxValue.mid = maxValue.hi = 0xFFFFFFFFu;
    NetDecimal one = decimal_multiply(1, 1);
    NetDecimal overflowed;
    check(!decimal_add_checked(maxValue, one, overflowed), "2^96-1 + 1 at scale 0 overflows like .NET");
    NetDecimal tenth = decimal_divide(one, 10);
    NetDecimal scaledMax = maxValue;
    scaledMax.scale = 1;
    check(decimal_add_checked(scaledMax, tenth, overflowed) && overflowed.scale == 0, "near-2^96 sum unscales");

    // Load progress clamps exactly as v1 MidiLoadProgress does.
    LoadProgress clamped("x", 0, 0, 25, 0, -5, 0);
    check(clamped.overall_total == 1 && clamped.overall_completed == 1 && clamped.stage_completed == 0 &&
        clamped.stage_total == 1, "progress clamps");

    // Index series lookups across a 4,096-entry segment boundary.
    IndexSeries series;
    for (int i = 0; i < 5000; ++i) series.append(IndexEntry{ i * 2, i });
    IndexEntry found;
    check(series.latest_before(8193, found) && found.value == 4096, "series lookup across segments");
    check(!series.latest_before(0, found) && series.latest_before(1, found) && found.value == 0, "series lookup bounds");

    // Chase: RPN data entry, increment clamp, Reset All Controllers.
    ChaseIndex chase;
    auto cc = [](int controller, int value) {
        IndexInput in = { 0, 0xB0, 3, static_cast<uint8_t>(controller), static_cast<uint8_t>(value) };
        return in;
    };
    int32_t index = 0;
    for (const IndexInput& in : { cc(101, 0), cc(100, 0), cc(6, 127), cc(38, 127), cc(96, 0), cc(7, 90), cc(121, 0),
             cc(10, 30) })
        chase.add(in, index++);
    chase.complete(CancellationCheck());
    check(chase.parameter_series_count() == 1 && chase.parameters(0)[0].values.count() == 3 &&
        chase.parameters(0)[0].values[2].value == 16383, "data increment clamps at 16383");
    std::array<ChannelReadout, 16> before = chase.attribute_readouts(6);
    std::array<ChannelReadout, 16> after = chase.attribute_readouts(8);
    check(before[0].volume == 90 && after[0].volume == 90 && after[0].pan == 30, "volume survives reset");
    std::vector<ChaseMessage> messages = chase.messages(6, nullptr, nullptr);
    // Volume; parameter 0/0 as 101,100,6,38; then the active selector 101,100.
    check(messages.size() == 7 && messages[0].bytes[1] == 7 && messages[1].bytes[1] == 101 &&
        messages[3].bytes[1] == 6 && messages[4].bytes[2] == 127 && messages[5].bytes[1] == 101,
        "chase emits controller, parameter group and active selector");
    check(chase.messages(7, nullptr, nullptr).size() == 1, "after reset only preserved volume remains");

    // DD-004: misuse of the models no longer leaves half-changed state or throws for a representable answer.
    {
        using namespace midibn::models;
        // A bitrate near Int64.Max: v1 threw OverflowException from (bytes x 10^7 + bitrate - 1) / bitrate.
        check(calculate_bitrate_microseconds(3, kInt64Max) == 1, "bitrate Int64.Max: three bytes take 1 us (rounded up)");
        check(calculate_bitrate_microseconds(0, kInt64Max) == 0, "bitrate Int64.Max: no bytes take no time");
        check(calculate_bitrate_microseconds(1, 31250) == 320 && calculate_bitrate_microseconds(3, 31250) == 960 &&
            calculate_bitrate_microseconds(1, 3) == 3333334 && calculate_bitrate_microseconds(1, 10000000) == 1,
            "ordinary bitrates round up exactly as before");

        // A negative timestamp is recorded as the clamped time 0 that expiry already uses; v1 recorded -5, so a later
        // -7 failed the monotonic check although both mean "time 0".
        ProgressiveRatePacer pacer(1000, 1000000, 64);
        bool threw = false;
        try { pacer.try_consume(-5); pacer.try_consume(-7); pacer.try_consume(0); }
        catch (const ModelException&) { threw = true; }
        check(!threw, "negative pacer timestamps are clamped consistently");

        // A second attack with an index already in the queue is refused and changes nothing.
        PendingMidiQueue queue(8, true);
        PendingMidiQueue::Entry attack;
        attack.event_index = 597;
        attack.paired_attack_index = -1;
        attack.is_note_on = true;
        queue.enqueue(attack);
        PendingMidiQueue::Entry other = attack;
        other.event_index = 600;
        queue.enqueue(other);
        threw = false;
        try { queue.enqueue(attack); }
        catch (const ModelException& e) { threw = std::string(e.type) == "ArgumentException"; }
        check(threw, "a duplicate attack index is still refused with the same exception");
        check(queue.count() == 2 && queue.eligible_count() == 2 && queue.event_indices() == std::vector<int32_t>({ 597, 600 }),
            "the refused duplicate left the queue unchanged");
        queue.enqueue(PendingMidiQueue::Entry{ 601, -1, true, false });
        check(queue.count() == 3 && queue.dequeue() == 597 && queue.dequeue() == 600 && queue.dequeue() == 601,
            "the queue keeps working after the refused duplicate");
    }

    // DD-005: a manual destination outside channels 1-16 leaves the correction selector empty instead of
    // pointing past its last entry (v1 threw while opening the dialog).
    {
        using namespace midibn::routing;
        TrackRoutingSettings settings;
        TrackLaneKey lane(0, 0);
        check(route_correction_index(settings, lane) == 0, "no manual destination: Automatic");
        settings.manual_destinations[lane] = 0;
        check(route_correction_index(settings, lane) == 1, "destination channel 1 is entry 1");
        settings.manual_destinations[lane] = 15;
        check(route_correction_index(settings, lane) == 16, "destination channel 16 is entry 16");
        settings.manual_destinations[lane] = 16;
        check(route_correction_index(settings, lane) == -1, "destination 16 (a 17th channel) leaves the selector empty");
        settings.manual_destinations[lane] = -3;
        check(route_correction_index(settings, lane) == -1, "a negative destination leaves the selector empty");
    }

    // 32-bit large-file warning threshold: half of the real user-mode address space (DD-114 draft).
    {
        const int64_t gib = 1024LL * 1024 * 1024;
        check(half_address_space_warning_threshold(0x7FFEFFFFull) == gib, "32-bit Windows / XP (0x7FFEFFFF): 1 GiB");
        check(half_address_space_warning_threshold(0xBFFEFFFFull) == gib + gib / 2, "/3GB (0xBFFEFFFF): 1.5 GiB");
        check(half_address_space_warning_threshold(0xFFFEFFFFull) == 2 * gib, "32-bit large-address-aware on 64-bit Windows (0xFFFEFFFF): 2 GiB");
        check(half_address_space_warning_threshold(0x7FFFFFFEFFFFull) == 64 * 1024 * gib, "64-bit user space (0x7FFFFFFEFFFF): 64 TiB");
        check(half_address_space_warning_threshold(0) == 0, "unknown address space: built-in value");
        PreflightCounts counts;
        counts.dispatchable_events = 9000000;
        counts.note_ons = 3000000;
        MemoryProjection builtIn = preflight_estimate(counts, 4);
        check(builtIn.warning_threshold == gib, "32-bit built-in threshold is still 1 GiB");
        MemoryProjection wide = preflight_estimate(counts, 4, 2 * gib);
        check(wide.warning_threshold == 2 * gib && wide.retained == builtIn.retained, "a given threshold replaces only the threshold");
        check(preflight_estimate(counts, 8).warning_threshold == 4 * gib, "64-bit threshold unchanged: 4 GiB");
        check(preflight_required(900LL * 1024 * 1024 / 64, 4) == preflight_required(900LL * 1024 * 1024 / 64, 4, 0), "0 means the built-in value");
        check(preflight_required(20LL * 1024 * 1024, 4, 2 * gib) == false && preflight_required(40LL * 1024 * 1024, 4, 2 * gib) == true,
            "the inspection starts at about (threshold - 64 MiB) / 64 of file size");
    }

    // the densest window the playback measurements are taken around.
    {
        using midibn::tools::densest_window;
        int64_t start = -1;
        long long count = -1;
        densest_window(std::vector<int64_t>(), 1000000, start, count);
        check(start == 0 && count == 0, "densest window of no events: start 0, count 0");
        // sparse (0, 5 s, 10 s), then a burst of 6 events from 20.0 s to 20.5 s, then one more at 30 s
        const std::vector<int64_t> t = { 0, 5000000, 10000000, 20000000, 20100000, 20200000, 20300000, 20400000, 20500000, 30000000 };
        densest_window(t, 1000000, start, count);
        check(start == 20000000 && count == 6, "densest 1 s window starts at the burst (20 s, 6 events)");
        densest_window(t, 300000, start, count);
        check(start == 20000000 && count == 3, "a 0.3 s window: 3 events, the first window with the most wins");
        densest_window(t, 1000, start, count);
        check(start == 0 && count == 1, "a window shorter than every gap holds one event: the first");
        densest_window(t, 100000000, start, count);
        check(start == 0 && count == 10, "a window longer than the song holds every event");
        // events at the same time all count; the window end is exclusive
        const std::vector<int64_t> same = { 100, 100, 100, 1000100, 1000100 };
        densest_window(same, 1000000, start, count);
        check(start == 100 && count == 3, "three simultaneous events then two 1 s later: the end of the window is exclusive");
    }

    rest.end();
    std::printf("timing: main total %lld ms\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - main_t0).count()));
    std::printf("%s: %d checks, %d failures\n", g_failures == 0 ? "PASS" : "FAIL", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

// step 1: the merged song + live event list and the MIDI In hand-off (included by unit_tests.cpp,
// which defines check()).
#pragma once

#include "midibn/engine/shared_live_view.h"

#include <atomic>
#include <thread>
#include <vector>


inline void test_shared_live_view()
{
    using namespace midibn;
    using engine::MergedLiveView;
    using engine::SharedLiveFeed;
    models::EventViewList list;
    const int64_t times[] = { 0, 10, 10, 20, 30 };
    for (int i = 0; i < 5; ++i)
        list.events.push_back(models::EventView::create(i * 100, times[i], 0, EventKind::NoteOn, 0, 0x90, i, 60, 100, 3));
    models::EventSource song(&list);
    MergedLiveView view(song);
    check(view.count() == 5 && view.live_count() == 0, "shared live: an empty merge is the song");
    check(view.at(3).micros == 20 && view.song_index_at_or_after(3) == 3, "shared live: no insertion keeps the song's indexes");
    SharedLiveFeed::Item key;
    key.status = 0x91; key.data1 = 64; key.data2 = 90;
    check(view.insert(10, key) == 3, "shared live: inserted after every event due at the same time");
    check(view.count() == 6 && view.is_live(3) && !view.is_live(2) && !view.is_live(4), "shared live: one live event");
    models::EventView v = view.at(3);
    check(v.micros == 10 && v.track == engine::kSharedLiveTrack && v.kind == EventKind::NoteOn && v.source_channel == 1 &&
        v.bytes[1] == 64 && v.tick == 200 && v.source_index == 0, "shared live: the live event's view");
    check(view.at(4).micros == 20 && view.at(4).source_index == 3, "shared live: a later song event moved up by one");
    {   // (third review F6): the adapters' identity check tells song event k from MIDI In key k
        models::EventSource merged(&view);
        check(song.holds(song.at(2), 2) && merged.holds(view.at(3), 3) && merged.holds(view.at(4), 4),
            "shared live: an event is found at its own position (song and merged view)");
        check(!merged.holds(song.at(0), 3), "shared live: song event 0 does not pass as key 0 (same number, other track)");
        check(!merged.holds(view.at(3), 0), "shared live: key 0 does not pass as song event 0 at position 0");
        check(!merged.holds(view.at(4), 3), "shared live: song event 3 does not pass at position 3, where key 0 sits (review 4 N1)");
    }
    check(view.song_index_at_or_after(3) == 3 && view.song_index_at_or_after(4) == 3 && view.song_index_at_or_after(2) == 2 &&
        view.song_index_at_or_after(5) == 4, "shared live: song indexes around a live event");
    check(view.insert(5, key) == 4 && view.at(4).micros == 10, "shared live: an earlier time never goes before an earlier live event");
    check(view.insert(25, key) == 6 && view.at(5).micros == 20 && view.at(6).track == engine::kSharedLiveTrack &&
        view.at(7).micros == 30 && view.at(6).source_index == 2, "shared live: inserted between song events");
    check(view.insert(1000, key) == 8 && view.count() == 9 && view.at(8).micros == 1000, "shared live: inserted after the song's end");
    check(view.song_index_at_or_after(8) == 5 && view.song_index_at_or_after(7) == 4, "shared live: song index after the end");
    bool ordered = true;
    for (int32_t i = 1; i < view.count(); ++i) if (view.at(i).micros < view.at(i - 1).micros) ordered = false;
    check(ordered, "shared live: times stay in order");
    SharedLiveFeed::Item sysex;
    sysex.sysex = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0xF7 };
    const int32_t at = view.insert(1000, sysex);
    uint8_t bytes[6] = {};
    view.copy_payload(view.at(at).source_index, bytes, sizeof bytes);
    check(at == 9 && view.at(at).data_length == 6 && bytes[3] == 0x42 && bytes[5] == 0xF7, "shared live: System Exclusive payload");

    SharedLiveFeed feed;
    check(feed.push(key) == SharedLiveFeed::Push::Refused, "shared live feed: closed refuses");
    feed.open();
    for (int i = 0; i < 3; ++i) {
        key.data1 = static_cast<uint8_t>(i);
        check(feed.push(key) == SharedLiveFeed::Push::Accepted, "shared live feed: accepts");
    }
    std::vector<SharedLiveFeed::Item> taken;
    feed.take(taken);
    check(taken.size() == 3 && taken[2].data1 == 2, "shared live feed: take in order");
    for (size_t i = 0; i < SharedLiveFeed::kCapacity; ++i) feed.push(key);
    check(feed.push(key) == SharedLiveFeed::Push::Full, "shared live feed: bounded");
    std::vector<SharedLiveFeed::Item> left;
    feed.close(left);
    check(left.size() == SharedLiveFeed::kCapacity && feed.push(key) == SharedLiveFeed::Push::Refused && !feed.is_open(),
        "shared live feed: close hands back what waited");

    // one writer (the worker) inserting while another thread reads: every read sees an ordered list
    MergedLiveView busy(song);
    std::atomic<int> done{ 0 };
    std::atomic<int> bad{ 0 };
    std::thread reader([&] {
        while (done.load() == 0) {
            const int32_t n = busy.count();
            int64_t previous = -1;
            for (int32_t i = 0; i < n; i += 97) {
                const int64_t m = busy.at(i).micros;
                if (m < previous) bad.store(1);
                previous = m;
            }
        }
    });
    for (int i = 0; i < 20000; ++i) busy.insert(i / 500, key);
    done.store(1);
    reader.join();
    check(bad.load() == 0 && busy.count() == 20005 && busy.at(20004).micros == 39, "shared live: reads while inserting");
}

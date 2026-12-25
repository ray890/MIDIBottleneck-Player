// Tests of the Android route layer against the stand-in target (no device, no JNI, no sound):
// message encoding, batching (one write per burst), SysEx assembly and chunking, reset, panic, failure handling.
// Built by v2/android/run-native-tests.ps1 (and runnable on any host with the core sources).
#include "fake_route_target.h"
#include "route_output.h"
#include "../send_thread_target.h"
// RoutedOutput (the player's output) is header only and lives next to player_jni.cpp; it needs no JNI call to be tested.
#include "../../../../android/core/src/main/cpp/routed_output.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <algorithm>
#include <thread>

using namespace midibn;
using namespace midibn::android;
using midibn::platform::OutputStatus;

static int g_failures = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

struct Rig {
    FakeRouteTarget* fake;
    std::unique_ptr<BatchingOutput> out;
    Rig()
    {
        std::unique_ptr<FakeRouteTarget> f(new FakeRouteTarget());
        fake = f.get();
        out.reset(new BatchingOutput(std::move(f)));
    }
};

static uint32_t pack(unsigned status, unsigned d1, unsigned d2) { return status | (d1 << 8) | (d2 << 16); }

static output::SystemExclusiveEvent sysex(uint8_t status, const std::vector<uint8_t>& bytes)
{
    output::SystemExclusiveEvent e;
    e.status = status;
    e.data = bytes.data();
    e.length = bytes.size();
    return e;
}

static void test_encoding()
{
    uint8_t b[3];
    CHECK(encode_short_message(pack(0x90, 60, 100), b) == 3 && b[0] == 0x90 && b[1] == 60 && b[2] == 100);
    CHECK(encode_short_message(pack(0x80, 60, 0), b) == 3);
    CHECK(encode_short_message(pack(0xA5, 60, 9), b) == 3);
    CHECK(encode_short_message(pack(0xB3, 7, 127), b) == 3 && b[0] == 0xB3);
    CHECK(encode_short_message(pack(0xC2, 5, 99), b) == 2 && b[1] == 5);
    CHECK(encode_short_message(pack(0xD2, 77, 99), b) == 2 && b[1] == 77);
    CHECK(encode_short_message(pack(0xEF, 0x7F, 0x7F), b) == 3 && b[1] == 0x7F && b[2] == 0x7F);
    CHECK(encode_short_message(pack(0x90, 0xFF, 0xFF), b) == 3 && b[1] == 0x7F && b[2] == 0x7F);   // data bytes masked to 7 bits
    CHECK(encode_short_message(0xF1 | (0x12 << 8), b) == 2 && b[1] == 0x12);
    CHECK(encode_short_message(pack(0xF2, 1, 2), b) == 3);
    CHECK(encode_short_message(pack(0xF3, 4, 0), b) == 2);
    const unsigned oneByte[] = {0xF6, 0xF8, 0xFA, 0xFB, 0xFC, 0xFE, 0xFF};
    for (unsigned s : oneByte) CHECK(encode_short_message(s, b) == 1 && b[0] == s);
    const unsigned rejected[] = {0x00, 0x40, 0x7F, 0xF0, 0xF4, 0xF5, 0xF7, 0xF9, 0xFD};
    for (unsigned s : rejected) CHECK(encode_short_message(s | (1 << 8), b) == 0);
}

static void test_open_close()
{
    Rig r;
    OutputStatus st = r.out->send_short(pack(0x90, 60, 64));
    CHECK(!st.ok() && st.kind == platform::OutputErrorKind::InvalidOperation);
    CHECK(r.out->open(0).ok() && r.out->is_open());
    CHECK(r.out->send_short(pack(0x90, 60, 64)).ok());
    CHECK(r.fake->writes.size() == 1 && r.fake->writes[0].size() == 3);
    CHECK(r.out->close().ok() && !r.out->is_open());
    CHECK(!r.out->send_short(pack(0x90, 60, 64)).ok());
    CHECK(r.out->open(0).ok() && r.out->send_short(pack(0x90, 61, 64)).ok());
    CHECK(r.out->enumerate().size() == 1);
    CHECK(r.out->panic().ok() == true);

    Rig bad;
    bad.fake->open_fails = true;
    OutputStatus o = bad.out->open(0);
    CHECK(!o.ok() && o.message == "Fake open failure." && !bad.out->is_open());
}

static void test_unbatched_one_write_each()
{
    Rig r;
    r.out->open(0);
    for (int i = 0; i < 10; ++i) CHECK(r.out->send_short(pack(0x90, i, 64)).ok());
    CHECK(r.fake->writes.size() == 10);
}

static void test_batching()
{
    Rig r;
    r.out->open(0);
    {
        platform::SendBatch batch(r.out.get());
        for (int i = 0; i < 100; ++i) {
            platform::OutputStatus f;
            CHECK(r.out->try_send_short(pack(i % 2 ? 0x80 : 0x90, i, 64), f));
        }
        CHECK(r.fake->writes.empty());              // nothing leaves before the burst ends
        CHECK(r.out->pending_bytes() == 300);
    }
    CHECK(r.fake->writes.size() == 1 && r.fake->writes[0].size() == 300);   // one write for the burst
    CHECK(r.fake->writes[0][0] == 0x90 && r.fake->writes[0][1] == 0 && r.fake->writes[0][3] == 0x80 && r.fake->writes[0][4] == 1);

    // many bursts: one write each
    for (int b = 0; b < 50; ++b) {
        platform::SendBatch batch(r.out.get());
        for (int i = 0; i < 20; ++i) r.out->send_short(pack(0xB0, 20, i));
    }
    CHECK(r.fake->writes.size() == 51);

    // an empty burst writes nothing
    { platform::SendBatch batch(r.out.get()); }
    CHECK(r.fake->writes.size() == 51);
}

static void test_big_burst_splits_on_message_boundaries()
{
    Rig r;
    r.out->open(0);
    std::vector<uint8_t> expected;
    {
        platform::SendBatch batch(r.out.get());
        for (int i = 0; i < 2000; ++i) {
            uint32_t m = (i % 3 == 0) ? pack(0xC0, i & 127, 0) : pack(0x90, i & 127, (i * 7) & 127);
            uint8_t b[3];
            size_t n = encode_short_message(m, b);
            expected.insert(expected.end(), b, b + n);
            r.out->send_short(m);
        }
    }
    CHECK(r.fake->writes.size() >= 2);
    for (const auto& w : r.fake->writes) {
        CHECK(w.size() <= kMaxRouteWrite);
        CHECK(w[0] == 0xC0 || w[0] == 0x90);       // every write starts at a message boundary
    }
    CHECK(r.fake->all_bytes() == expected);
}

static void test_sysex()
{
    Rig r;
    r.out->open(0);
    // order: a buffered short message goes out before the SysEx message
    r.out->begin_send_batch();
    r.out->send_short(pack(0x90, 60, 64));
    std::vector<uint8_t> a = {0xF0, 1, 2, 3};
    CHECK(r.out->send_long(sysex(0xF0, a)).ok());       // unfinished: nothing sent
    CHECK(r.fake->writes.size() == 0);
    std::vector<uint8_t> b = {4, 5, 0xF7};
    CHECK(r.out->send_long(sysex(0xF7, b)).ok());       // completes the packet
    CHECK(r.fake->writes.size() == 2);
    CHECK(r.fake->writes[0] == std::vector<uint8_t>({0x90, 60, 64}));
    CHECK(r.fake->writes[1] == std::vector<uint8_t>({0xF0, 1, 2, 3, 4, 5, 0xF7}));
    r.out->end_send_batch();
    CHECK(r.fake->writes.size() == 2);

    CHECK(r.out->send_long(sysex(0xF0, std::vector<uint8_t>())).ok());   // zero length ignored
    CHECK(r.fake->writes.size() == 2);

    // a complete message in one event
    std::vector<uint8_t> whole = {0xF0, 0x7E, 0x7F, 9, 1, 0xF7};
    CHECK(r.out->send_long(sysex(0xF0, whole)).ok());
    CHECK(r.fake->writes.back() == whole);

    // a long message is cut into pieces, in order
    std::vector<uint8_t> big(2500, 0x55);
    big.front() = 0xF0;
    big.back() = 0xF7;
    size_t before = r.fake->writes.size();
    CHECK(r.out->send_long(sysex(0xF0, big)).ok());
    CHECK(r.fake->writes.size() - before == 3);
    std::vector<uint8_t> joined;
    for (size_t i = before; i < r.fake->writes.size(); ++i) {
        CHECK(r.fake->writes[i].size() <= kMaxRouteWrite);
        joined.insert(joined.end(), r.fake->writes[i].begin(), r.fake->writes[i].end());
    }
    CHECK(joined == big);
}

static void test_reset_and_panic()
{
    Rig r;
    r.out->open(0);
    r.out->begin_send_batch();
    r.out->send_short(pack(0x90, 60, 64));
    std::vector<uint8_t> a = {0xF0, 1, 2};
    r.out->send_long(sysex(0xF0, a));
    CHECK(r.out->reset().ok());
    CHECK(r.out->pending_bytes() == 0 && r.fake->discard_calls == 1);
    std::vector<uint8_t> tail = {3, 0xF7};
    CHECK(r.out->send_long(sysex(0xF7, tail)).ok());   // the unfinished packet was dropped: a bare tail is not sent as a complete message
    r.out->end_send_batch();
    // the F7 tail alone is not complete: nothing written at all
    CHECK(r.fake->writes.empty());

    CHECK(r.out->panic().ok());
    CHECK(r.fake->writes.size() == 1 && r.fake->writes[0].size() == 144);
    const std::vector<uint8_t>& p = r.fake->writes[0];
    CHECK(p[0] == 0xB0 && p[1] == 120 && p[2] == 0 && p[3] == 0xB0 && p[4] == 123 && p[6] == 0xB0 && p[7] == 64 && p[8] == 0);
    CHECK(p[141] == 0xBF && p[142] == 64 && p[143] == 0);

    CHECK(platform::reset_and_silence(r.out.get()).ok());
    CHECK(r.fake->writes.size() == 2 && r.fake->discard_calls == 2);

    Rig closed;
    CHECK(closed.out->panic().ok() && closed.out->reset().ok());   // closed output: nothing to do
}

static void test_failures()
{
    // the device disappears during a burst: the failure surfaces on the next call and stays until reopened
    Rig r;
    r.out->open(0);
    r.out->send_short(pack(0x90, 60, 64));          // write 0 works
    r.fake->fail_after_writes = 1;
    r.out->begin_send_batch();
    platform::OutputStatus f;
    CHECK(r.out->try_send_short(pack(0x90, 61, 64), f));   // buffered
    r.out->end_send_batch();                                // the write fails here
    CHECK(!r.out->try_send_short(pack(0x90, 62, 64), f));
    CHECK(f.kind == platform::OutputErrorKind::IoError && f.message == "Fake device unplugged.");
    OutputStatus again = r.out->send_short(pack(0x90, 63, 64));
    CHECK(!again.ok() && again.message == f.message);       // send_short and try_send_short report the same status
    CHECK(r.fake->writes.size() == 1);                      // no further attempts on the dead device
    CHECK(!r.out->panic().ok());
    CHECK(r.out->reset().ok());                             // reset never fails
    CHECK(r.out->close().ok());
    r.fake->fail_after_writes = -1;
    CHECK(r.out->open(0).ok() && r.out->send_short(pack(0x90, 60, 64)).ok());

    // unplug reported from another thread's callback
    Rig l;
    l.out->open(0);
    l.out->set_lost("The MIDI device was unplugged.");
    OutputStatus lost = l.out->send_short(pack(0x90, 60, 64));
    CHECK(!lost.ok() && lost.message == "The MIDI device was unplugged.");
    CHECK(l.fake->writes.empty());
    CHECK(l.out->send_long(sysex(0xF0, std::vector<uint8_t>({0xF0, 1, 0xF7}))).message == "The MIDI device was unplugged.");

    // invalid message
    Rig v;
    v.out->open(0);
    OutputStatus bad = v.out->send_short(0x40);
    CHECK(!bad.ok() && bad.kind == platform::OutputErrorKind::InvalidOperation);

    // a failed write in the middle of an oversized burst is reported by the call that triggered it
    Rig m;
    m.out->open(0);
    m.fake->fail_after_writes = 0;
    m.out->begin_send_batch();
    bool failedSomewhere = false;
    for (int i = 0; i < 1000; ++i) {
        platform::OutputStatus s;
        if (!m.out->try_send_short(pack(0x90, 60, 64), s)) { failedSomewhere = true; break; }
    }
    CHECK(failedSomewhere);
    m.out->end_send_batch();
}

static void test_dense_file_write_count()
{
    // 100,000 messages in 400 engine bursts: 400 writes, not 100,000
    Rig r;
    r.out->open(0);
    for (int b = 0; b < 400; ++b) {
        platform::SendBatch batch(r.out.get());
        for (int i = 0; i < 250; ++i) {
            platform::OutputStatus f;
            r.out->try_send_short(pack(0x90, i & 127, 64), f);
        }
    }
    CHECK(r.fake->writes.size() == 400 * 1 + 0 || r.fake->writes.size() <= 400 * 1);   // 750 bytes per burst fits one write
    CHECK(r.out->write_count() == r.fake->writes.size());
}

// ---------------------------------------------------------------------------------------- RoutedOutput (player output)

// Stand-in for the Java catalog: two routes (hardware with 2 devices, "synth" with 1). open_device makes what the Java
// route does through RouteNative: a BatchingOutput over a FakeRouteTarget, attached as current_route_output().
struct FakeCatalog : RouteCatalog {
    int meter_restarts = 0, statistics_restarts_seen = 0;
    void restart_level_meter() override { ++meter_restarts; }
    void restart_statistics() override { ++statistics_restarts_seen; }
    int list_calls = 0, open_calls = 0, close_calls = 0;
    std::string open_error;
    std::string last_name;
    size_t last_route = 99, last_index = 99;
    FakeRouteTarget* target = nullptr;          // target of the most recent open
    std::vector<std::string> hardware{"Piano", "Module - port 2"};
    std::vector<std::string> synth{"Built-in synthesizer"};

    size_t route_count() override { return 2; }
    std::vector<std::string> list_devices(size_t route) override
    {
        ++list_calls;
        return route == 0 ? hardware : synth;
    }
    std::string open_device(size_t route, size_t index, const std::string& name) override
    {
        ++open_calls;
        last_route = route; last_index = index; last_name = name;
        if (!open_error.empty()) return open_error;
        std::unique_ptr<FakeRouteTarget> t(new FakeRouteTarget());
        target = t.get();
        std::shared_ptr<BatchingOutput> out(new BatchingOutput(std::move(t)));
        out->open(0);
        set_current_route_output(out);
        return std::string();
    }
    void close_route(size_t) override
    {
        ++close_calls;
        std::shared_ptr<BatchingOutput> out = current_route_output();
        set_current_route_output(nullptr);
        if (out) out->close();
    }
};

struct SilentCatalog : FakeCatalog {
    std::string open_device(size_t, size_t, const std::string&) override
    {
        set_current_route_output(nullptr);
        return std::string();
    }
};

struct EmptyCatalog : FakeCatalog {
    size_t route_count() override { return 0; }
};

static void test_routed_output()
{
    set_current_route_output(nullptr);
    std::shared_ptr<FakeCatalog> cat(new FakeCatalog());
    RoutedOutput out(cat);

    // the player's restart of its statistics reaches the synths, and the count the Java figures follow goes on by one
    const uint32_t restarts = statistics_restarts().load();
    out.new_song_started();
    CHECK(cat->meter_restarts == 1 && cat->statistics_restarts_seen == 0 && statistics_restarts().load() == restarts);
    out.restart_statistics();
    CHECK(cat->statistics_restarts_seen == 1 && statistics_restarts().load() == restarts + 1);

    // list: hardware devices first, then the synth route; ids encode route and device index; names as the routes give them
    std::vector<platform::OutputDeviceInfo> list = out.enumerate();
    CHECK(list.size() == 3);
    CHECK(list[0].name == "Piano" && list[0].device_id == RoutedOutput::make_id(0, 0));
    CHECK(list[1].name == "Module - port 2" && list[1].device_id == RoutedOutput::make_id(0, 1));
    CHECK(list[2].name == "Built-in synthesizer" && list[2].device_id == RoutedOutput::make_id(1, 0));
    CHECK(RoutedOutput::route_of(list[2].device_id) == 1 && RoutedOutput::index_of(list[1].device_id) == 1);
    CHECK(cat->list_calls == 2);

    // sends before open fail with a plain message
    OutputStatus st = out.send_short(pack(0x90, 60, 64));
    CHECK(!st.ok() && st.kind == platform::OutputErrorKind::InvalidOperation && !out.is_open());

    // open reaches the catalog with route, index and name, and attaches the shared output
    CHECK(out.open(list[1].device_id).ok());
    CHECK(cat->open_calls == 1 && cat->last_route == 0 && cat->last_index == 1 && cat->last_name == "Module - port 2");
    CHECK(out.is_open() && cat->target != nullptr);
    CHECK(current_route_output() && current_route_output()->is_open());

    // sends reach the target; the catalog (the Java side) is not called again
    const int listBefore = cat->list_calls, openBefore = cat->open_calls, closeBefore = cat->close_calls;
    CHECK(out.send_short(pack(0x90, 60, 64)).ok());
    CHECK(cat->target->writes.size() == 1 && cat->target->writes[0] == std::vector<uint8_t>({0x90, 60, 64}));
    out.begin_send_batch();
    platform::OutputStatus f;
    for (int i = 0; i < 100; ++i) CHECK(out.try_send_short(pack(0x90, 61, 64), f));
    CHECK(cat->target->writes.size() == 1);   // buffered
    out.end_send_batch();
    CHECK(cat->target->writes.size() == 2 && cat->target->writes[1].size() == 300);   // one write for the burst
    CHECK(out.send_long(sysex(0xF0, std::vector<uint8_t>({0xF0, 0x7E, 0xF7}))).ok());
    CHECK(cat->target->writes.back() == std::vector<uint8_t>({0xF0, 0x7E, 0xF7}));
    CHECK(out.panic().ok() && cat->target->all_bytes().size() > 144);
    CHECK(out.reset().ok() && cat->target->discard_calls == 1);
    CHECK(cat->list_calls == listBefore && cat->open_calls == openBefore && cat->close_calls == closeBefore);

    // the device is lost: sends report the message, nothing reaches the target
    const size_t writesBefore = cat->target->writes.size();
    current_route_output()->set_lost("The MIDI device \"Module\" was unplugged. Choose the output again.");
    st = out.send_short(pack(0x90, 62, 64));
    CHECK(!st.ok() && st.kind == platform::OutputErrorKind::IoError && st.message.find("unplugged") != std::string::npos);
    CHECK(cat->target->writes.size() == writesBefore);
    CHECK(!out.try_send_short(pack(0x90, 62, 64), f) && f.message == st.message);

    // close goes to the catalog; later sends fail; the output can be opened again (another route)
    CHECK(out.close().ok() && !out.is_open() && cat->close_calls == 1);
    CHECK(!out.send_short(pack(0x90, 62, 64)).ok());
    CHECK(out.panic().ok() && out.reset().ok());
    CHECK(out.open(list[2].device_id).ok() && cat->last_route == 1 && cat->last_name == "Built-in synthesizer");
    CHECK(out.send_short(pack(0x90, 70, 64)).ok() && cat->target->writes.size() == 1);

    // Play after Stop asks for the same device again: it is not closed first, the catalog is only asked to open it
    {
        const int closesSame = cat->close_calls, opensSame = cat->open_calls;
        CHECK(out.open(list[2].device_id).ok() && cat->close_calls == closesSame && cat->open_calls == opensSame + 1);
        CHECK(out.is_open() && out.send_short(pack(0x90, 71, 64)).ok());
    }

    // opening another device while open leaves the closing of the first to the catalog (the new device may already be open)
    const int closes = cat->close_calls;
    CHECK(out.open(list[0].device_id).ok() && cat->close_calls == closes && cat->last_name == "Piano");

    // open failures pass the route's text on and leave the output closed
    cat->open_error = "The MIDI device is in use by another app.";
    OutputStatus bad = out.open(list[1].device_id);   // another device than the open one (the same one stays as it is, see above)
    CHECK(!bad.ok() && bad.message == "The MIDI device is in use by another app." && !out.is_open());
    cat->open_error.clear();

    // the catalog says ok but attached nothing: a plain failure, not a crash
    std::shared_ptr<FakeCatalog> silent(new SilentCatalog());
    RoutedOutput none(silent);
    none.enumerate();
    OutputStatus s2 = none.open(RoutedOutput::make_id(0, 0));
    CHECK(!s2.ok() && !none.is_open());

    // no routes at all is "None" only
    std::shared_ptr<FakeCatalog> empty(new EmptyCatalog());
    RoutedOutput nothing(empty);
    CHECK(nothing.enumerate().empty());

    set_current_route_output(nullptr);
}

// the write trace is off by default (no record), and records bytes, time and result of each write when on.
// ---------------------------------------------------------------------------------------- the -10000 leak

// Android's MidiDeviceServer lets ONE client hold a given input port: while a port is held, every open of it fails
// (AMidi: AMEDIA_ERROR_UNKNOWN, -10000). This target holds the port from take() until release() or its destruction,
// like AMidiRouteTarget (whose engine-side close() leaves the port attached).
struct PortServer { int holders = 0; int opens = 0; int refused = 0; int releases = 0; };

class PortHoldingTarget : public RouteTarget {
public:
    explicit PortHoldingTarget(PortServer* s) : server_(s) { }
    ~PortHoldingTarget() override { release(); }
    const char* name() const override { return "PortHolding"; }
    bool open(uint32_t, std::string&) override { return held_; }
    void close() override { }                       // the engine closing its output keeps the device attached
    void release() override { if (held_) { held_ = false; --server_->holders; ++server_->releases; } }
    bool is_open() const override { return held_; }
    bool write(const uint8_t*, size_t, std::string&) override { return held_; }
    // The Java side's open: false (and a refusal counted) when the port is already held.
    bool take()
    {
        if (server_->holders > 0) { ++server_->refused; return false; }
        ++server_->holders; ++server_->opens; held_ = true;
        return true;
    }
private:
    PortServer* server_;
    bool held_ = false;
};

// The Java route as the catalog sees it: open = detach the old output, then attach a new one; close = detach.
// `old_detach` reproduces the 2.0 behaviour (close() only), otherwise the fixed one (release_target()).
struct PortCatalog : RouteCatalog {
    PortServer server;
    bool old_detach = false;
    size_t route_count() override { return 1; }
    std::vector<std::string> list_devices(size_t) override { return std::vector<std::string>(1, "BASSMIDI Synth"); }
    void detach()
    {
        std::shared_ptr<BatchingOutput> out = current_route_output();
        set_current_route_output(nullptr);
        if (!out) return;
        if (old_detach) out->close(); else out->release_target();
    }
    std::string open_device(size_t, size_t, const std::string&) override
    {
        detach();
        std::unique_ptr<PortHoldingTarget> t(new PortHoldingTarget(&server));
        if (!t->take()) return "The MIDI port of the device could not be opened. Another app may be using it. (native error -10000)";
        std::shared_ptr<BatchingOutput> out(new BatchingOutput(std::move(t)));
        out->open(0);
        set_current_route_output(out);
        return std::string();
    }
    void close_route(size_t) override { detach(); }
};

static void test_port_released_when_route_closes()
{
    for (int variant = 0; variant < 2; ++variant) {
        set_current_route_output(nullptr);
        std::shared_ptr<PortCatalog> cat(new PortCatalog());
        cat->old_detach = variant == 0;
        RoutedOutput out(cat);
        const uint32_t id = RoutedOutput::make_id(0, 0);
        out.enumerate();
        CHECK(out.open(id).ok());
        CHECK(cat->server.holders == 1);
        // The player goes to the background while idle: the route is closed behind the output's back (OutputOpener.closeHardwareAsync).
        cat->close_route(0);
        CHECK(!out.is_open());                         // "No MIDI output device is open."
        // Back in the player: the same device is opened again (Play or MIDI In on).
        OutputStatus again = out.open(id);
        if (variant == 0) {
            CHECK(!again.ok());                       // the 2.0 behaviour: the port is still held by the dead output -> -10000, for good
            CHECK(cat->server.refused >= 1);
            OutputStatus third = out.open(id);
            CHECK(!third.ok());
            CHECK(cat->server.holders == 1);          // the leak: one holder, nobody using it
        } else {
            CHECK(again.ok());                        // fixed: the port was given back at the close
            CHECK(out.is_open());
            CHECK(cat->server.refused == 0);
            CHECK(cat->server.holders == 1 && cat->server.opens == 2 && cat->server.releases == 1);
        }
        set_current_route_output(nullptr);             // the output (and its fake target, which points into cat->server) must not outlive cat: ASan/TSan found a use-after-free here
    }
}

static void test_port_never_held_twice_over_many_reopens()
{
    set_current_route_output(nullptr);
    std::shared_ptr<PortCatalog> cat(new PortCatalog());
    RoutedOutput out(cat);
    const uint32_t id = RoutedOutput::make_id(0, 0);
    out.enumerate();
    for (int round = 0; round < 5; ++round) {      // reopen again and again: never more than one holder, never a refusal
        CHECK(out.open(id).ok());
        CHECK(cat->server.holders == 1);
        cat->close_route(0);                       // lost or released between the opens
        CHECK(cat->server.holders == 0);
    }
    CHECK(cat->server.refused == 0 && cat->server.opens == 5 && cat->server.releases == 5);
    set_current_route_output(nullptr);             // the output (and its fake target, which points into cat->server) must not outlive cat
}

static void test_write_trace()
{
    write_trace_enable(false);
    {
        Rig rig;
        rig.out->open(0);
        rig.out->send_short(pack(0x90, 60, 100));
        CHECK(write_trace_snapshot().empty());   // off: nothing recorded
    }
    write_trace_enable(true);
    {
        Rig rig;
        rig.out->open(0);
        rig.out->begin_send_batch();
        rig.out->send_short(pack(0x90, 60, 100));
        rig.out->send_short(pack(0x80, 60, 0));
        rig.out->end_send_batch();
        rig.out->send_short(pack(0xB0, 64, 127));
        std::vector<WriteTraceRecord> r = write_trace_snapshot();
        CHECK(r.size() == 2);
        if (r.size() == 2) {
            CHECK(r[0].bytes == 6 && r[0].result == 6 && r[0].duration_ns >= 0 && r[0].route == 0);
            CHECK(r[1].bytes == 3 && r[1].start_ns >= r[0].start_ns);
        }
        rig.fake->fail_after_writes = 2;
        rig.out->send_short(pack(0xB0, 64, 0));
        r = write_trace_snapshot();
        CHECK(r.size() == 3 && r[2].result == -1);   // a failed write is recorded as -1
    }
    write_trace_enable(true);   // turning it on clears the ring
    CHECK(write_trace_snapshot().empty());
    write_trace_enable(false);
}

// a slow device (the "USB2.0-MIDI" cable: a 1000-byte write takes a third of a second) gets smaller writes so that
// the engine's figure for what the output has accepted moves often; nothing is lost or reordered; a fast device is back to
// large writes.
static void test_slow_device_gets_smaller_writes()
{
    Rig r;
    r.out->open(0);
    r.fake->nanoseconds_per_byte = 300000;   // 0.3 ms per byte: the cable's speed (about 3,000 bytes/s)
    std::vector<uint8_t> expected;
    auto burst = [&](int messages, int seed) {
        platform::SendBatch batch(r.out.get());
        for (int i = 0; i < messages; ++i) {
            uint32_t m = pack(0x90, (i + seed) & 127, 64);
            uint8_t b[3];
            size_t n = encode_short_message(m, b);
            expected.insert(expected.end(), b, b + n);
            platform::OutputStatus f;
            CHECK(r.out->try_send_short(m, f));
        }
    };
    CHECK(r.out->write_cap() == kMaxRouteWrite);
    burst(300, 0);   // the first burst is one 900-byte write: it shows the device is slow
    CHECK(r.out->write_cap() < kMaxRouteWrite / 4);
    const size_t first = r.fake->writes.size();
    for (int b = 1; b < 4; ++b) burst(300, b);
    size_t largest = 0;
    for (size_t i = first; i < r.fake->writes.size(); ++i) {
        if (r.fake->writes[i].size() > largest) largest = r.fake->writes[i].size();
        CHECK(r.fake->writes[i].size() % 3 == 0);                       // whole messages only
    }
    CHECK(largest <= 150);   // about 20 ms at this speed (66 bytes), never the 1000-byte writes of before
    CHECK(r.fake->writes.size() - first >= 20);
    CHECK(r.fake->all_bytes() == expected);   // same bytes, same order
    // The device gets fast again: back to large writes after a few quick ones.
    r.fake->nanoseconds_per_byte = 0;
    for (int b = 0; b < 12; ++b) burst(300, b);
    CHECK(r.out->write_cap() == kMaxRouteWrite);
    CHECK(r.fake->all_bytes() == expected);
    // A new device starts with large writes.
    r.fake->nanoseconds_per_byte = 300000;
    burst(300, 5);
    CHECK(r.out->write_cap() < kMaxRouteWrite);
    r.out->open(0);
    CHECK(r.out->write_cap() == kMaxRouteWrite);
}

// the Java side detaches the output (release_target) from another thread while the engine is inside a send. The
// close must wait for the write in progress: a target that sees close() or release() while its write runs is a failure.
struct SlowWriteTarget : RouteTarget {
    std::atomic<bool> in_write{false};
    std::atomic<bool> overlap{false};
    std::atomic<int> writes{0};
    std::atomic<int> closes{0};
    std::atomic<int> releases{0};
    bool opened = false;
    const char* name() const override { return "slow-write"; }
    bool open(uint32_t, std::string&) override { opened = true; return true; }
    void close() override { if (in_write.load()) overlap = true; ++closes; opened = false; }
    void release() override { if (in_write.load()) overlap = true; ++releases; }
    bool is_open() const override { return opened; }
    bool write(const uint8_t*, size_t, std::string&) override
    {
        in_write = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        in_write = false;
        ++writes;
        return true;
    }
};

static void test_release_target_waits_for_a_send_in_progress()
{
    std::unique_ptr<SlowWriteTarget> t(new SlowWriteTarget());
    SlowWriteTarget* target = t.get();
    BatchingOutput out(std::move(t));
    CHECK(out.open(0).ok());
    std::atomic<bool> sending{false};
    OutputStatus sent;
    std::thread engine([&] {
        sending = true;
        sent = out.send_short(pack(0x90, 60, 100));   // unbatched: one write at once (60 ms)
    });
    while (!sending.load()) std::this_thread::yield();
    while (!target->in_write.load()) std::this_thread::yield();   // the engine is inside the write now
    out.release_target();                                           // the detach from the Java thread
    engine.join();
    CHECK(sent.ok());                       // the message in flight was written whole
    CHECK(!target->overlap.load());         // the close did not land in the middle of the write
    const int writes_done = target->writes.load();   // 1, or 2 when the sender closed first and sent its all-notes-off
    CHECK(writes_done == 1 || writes_done == 2);
    CHECK(target->closes.load() >= 1 && target->releases.load() == 1);
    CHECK(!out.is_open());
    // after the detach a send answers "no output is open" and writes nothing
    OutputStatus late = out.send_short(pack(0x90, 61, 100));
    CHECK(!late.ok() && target->writes.load() == writes_done);
}

// Many sends on one thread against repeated opens and closes on another: nothing overlaps and nothing crashes.
static void test_close_and_open_against_a_burst_of_sends()
{
    std::unique_ptr<FakeRouteTarget> f(new FakeRouteTarget());
    BatchingOutput out(std::move(f));
    CHECK(out.open(0).ok());
    std::atomic<bool> stop{false};
    std::thread engine([&] {
        while (!stop.load()) {
            out.begin_send_batch();
            for (int i = 0; i < 20; ++i) { OutputStatus s = out.send_short(pack(0x90, 60 + i, 100)); (void)s; }
            out.end_send_batch();
        }
    });
    for (int i = 0; i < 200; ++i) {
        out.release_target();
        out.open(0);
        std::this_thread::yield();
    }
    stop = true;
    engine.join();
    CHECK(true);   // reaching here without a crash is the check (run under a sanitizer for the data race itself)
}

// (review B-1): RoutedOutput's own pointer to the output must stay valid while the controller closes and opens
// the device and a sender is in the middle of a send. Run under ThreadSanitizer: the old unlocked read of that pointer is
// reported as a data race there (and could use a freed output).
static void test_routed_output_close_races_sends()
{
    set_current_route_output(nullptr);
    std::shared_ptr<FakeCatalog> cat(new FakeCatalog());
    RoutedOutput out(cat);
    out.enumerate();
    const uint32_t id = RoutedOutput::make_id(0, 0);
    CHECK(out.open(id).ok());
    std::atomic<bool> stop{false};
    std::atomic<int> sends{0};
    std::vector<std::thread> senders;
    for (int t = 0; t < 2; ++t)
        senders.emplace_back([&] {
            OutputStatus failure;
            while (!stop.load()) {
                out.try_send_short(pack(0x90, 60, 100), failure);
                out.try_send_short(pack(0x80, 60, 0), failure);
                ++sends;
            }
        });
    for (int i = 0; i < 300; ++i) {
        out.close();
        out.open(id);
        std::this_thread::yield();
    }
    stop = true;
    for (std::thread& th : senders) th.join();
    CHECK(sends.load() > 0);
    set_current_route_output(nullptr);
}

// a write that blocks (a full AMidi socket) must not hold a close for ever. release_target returns within about
// 500 ms without closing; the sending thread closes the port itself when its write returns, and never while the write is inside.
struct BlockedWriteTarget : RouteTarget {
    std::atomic<bool> in_write{false};
    std::atomic<bool> release_write{false};
    std::atomic<bool> overlap{false};
    std::atomic<int> closes{0};
    std::atomic<int> releases{0};
    std::atomic<int> writes{0};
    std::atomic<int> closes_at_last_write{-1};
    std::atomic<int> sender_releases{0};
    bool opened = false;
    const char* name() const override { return "blocked-write"; }
    bool open(uint32_t, std::string&) override { opened = true; return true; }
    void close() override { if (in_write.load()) overlap = true; ++closes; opened = false; }
    void release() override { if (in_write.load()) overlap = true; ++releases; }
    void release_sender() override { ++sender_releases; }   // does not unblock a socket write, like the AMidi target
    bool is_open() const override { return opened; }
    bool write(const uint8_t*, size_t, std::string&) override
    {
        in_write = true;
        while (!release_write.load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        in_write = false;
        ++writes;
        closes_at_last_write = closes.load();
        return true;
    }
};

static void test_release_target_gives_up_after_500ms_behind_a_stuck_write()
{
    std::unique_ptr<BlockedWriteTarget> t(new BlockedWriteTarget());
    BlockedWriteTarget* target = t.get();
    std::shared_ptr<BatchingOutput> out(new BatchingOutput(std::move(t)));   // the engine's owner, like RoutedOutput
    CHECK(out->open(0).ok());
    std::atomic<bool> sending{false};
    OutputStatus sent;
    std::thread engine([out, &sending, &sent] {
        sending = true;
        sent = out->send_short(pack(0x90, 60, 100));
    });
    while (!sending.load()) std::this_thread::yield();
    while (!target->in_write.load()) std::this_thread::yield();
    const int closes0 = target->closes.load();   // open() closes once first
    const auto t0 = std::chrono::steady_clock::now();
    const bool closed_here = out->release_target();     // the Java thread's detach; its own pointer is dropped at once
    const long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(!closed_here);
    CHECK(ms >= 400 && ms < 1500);                        // about 500 ms, never for ever
    CHECK(target->closes.load() == closes0 && target->releases.load() == 0);   // nothing closed while the write is inside
    CHECK(out->close_requested());
    CHECK(target->sender_releases.load() >= 1);            // the target was asked to let its sender go
    target->release_write = true;                          // the write returns
    engine.join();
    CHECK(sent.ok());
    CHECK(!target->overlap.load());
    CHECK(target->writes.load() == 2);                     // the message, then the deferred close's all-notes-off
    CHECK(target->closes_at_last_write.load() == closes0);   // the all-notes-off went out before the port was closed
    CHECK(target->closes.load() == closes0 + 1 && target->releases.load() == 1);   // closed exactly once, by the sending thread, after the write
    CHECK(!out->close_requested() && !out->is_open());
    OutputStatus late = out->send_short(pack(0x90, 61, 100));
    CHECK(!late.ok() && target->writes.load() == 2);
}

// (review P2-A): after a close that gave up, every outside reference may be dropped (the caller's, the engine's
// RoutedOutput's) while the write is still stuck. The output keeps itself alive until the sending thread has closed it, and
// is freed only after that thread has let go of the lock. Under AddressSanitizer a freed output would be reported at once.
struct DiesTarget : BlockedWriteTarget {
    std::atomic<bool>* destroyed = nullptr;
    std::atomic<int>* closes_seen = nullptr;
    ~DiesTarget() override { if (closes_seen) *closes_seen = closes.load(); if (destroyed) *destroyed = true; }
};

static void test_output_outlives_every_reference_while_a_write_is_stuck()
{
    std::atomic<bool> destroyed{false};
    std::atomic<int> closes_seen{-1};
    std::unique_ptr<DiesTarget> t(new DiesTarget());
    DiesTarget* target = t.get();
    target->destroyed = &destroyed;
    target->closes_seen = &closes_seen;
    std::shared_ptr<BatchingOutput> out(new BatchingOutput(std::move(t)));
    BatchingOutput* raw = out.get();               // the sending thread holds no owner of its own, like the engine's worker
    CHECK(raw->open(0).ok());
    std::atomic<bool> sending{false};
    std::atomic<bool> sent_ok{false};
    std::thread engine([raw, &sending, &sent_ok] {
        sending = true;
        sent_ok = raw->send_short(pack(0x90, 60, 100)).ok();
    });
    while (!sending.load()) std::this_thread::yield();
    while (!target->in_write.load()) std::this_thread::yield();
    CHECK(!out->release_target());                 // gave up after about 500 ms
    out.reset();                                   // every outside reference gone (nativeDetach's and the player's)
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!destroyed.load());                      // still alive: the write is inside it
    target->release_write = true;                  // the write returns; the sender closes the port, lets go, frees the output
    engine.join();
    CHECK(sent_ok.load());
    CHECK(destroyed.load());
    CHECK(closes_seen.load() == 2);                // open() closes once first, then the one deferred close
}

// (P3-1): a late detach releases the waiting sender but does not switch the shared send gate off until the next Play.
static void test_release_target_leaves_send_gate_armed_for_the_next_write()
{
    SendGate::get().resume();
    std::unique_ptr<FakeRouteTarget> f(new FakeRouteTarget());
    BatchingOutput out(std::move(f));
    CHECK(out.open(0).ok());
    CHECK(out.release_target());
    CHECK(!SendGate::get().released());
    SendGate::get().resume();
}

// a write stuck inside a switched-off Bluetooth device.
static const char* const kClosedText = "The connection to the MIDI device was closed.";

struct StallTarget : RouteTarget {
    std::mutex m;
    std::vector<std::vector<uint8_t> > got;
    std::atomic<int> writes{0};
    std::atomic<int> releases{0};
    std::atomic<bool> in_write{false};
    std::atomic<bool> overlap{false};
    std::atomic<bool>* destroyed = nullptr;
    std::atomic<bool>* destroyed_in_write = nullptr;
    int block_at = -1;
    std::atomic<int> block_at2{-1};   // a second stall (set by the test while it runs)
    int block_ms = 5000;
    std::atomic<int> fail_from{-1};   // from this write on, the device answers "connection closed"
    bool opened = false;
    ~StallTarget() override { if (destroyed_in_write) *destroyed_in_write = in_write.load(); if (destroyed) *destroyed = true; }
    const char* name() const override { return "stall"; }
    bool open(uint32_t, std::string&) override { opened = true; return true; }
    void close() override { if (in_write.load()) overlap = true; opened = false; }
    void release() override { if (in_write.load()) overlap = true; ++releases; }
    bool is_open() const override { return opened; }
    bool write(const uint8_t* d, size_t n, std::string& error) override
    {
        const int idx = writes.fetch_add(1);
        if (fail_from.load() >= 0 && idx >= fail_from.load()) { error = kClosedText; return false; }
        in_write = true;
        if (idx == block_at || idx == block_at2.load()) std::this_thread::sleep_for(std::chrono::milliseconds(block_ms));
        { std::lock_guard<std::mutex> g(m); got.push_back(std::vector<uint8_t>(d, d + n)); }
        in_write = false;
        return true;
    }
};

static std::unique_ptr<RouteTarget> threaded(std::unique_ptr<StallTarget> inner, int limit_ms = kStuckWriteLimitMs)
{
#ifdef MIDIBN_BTSTUCK_UNDO
    (void)limit_ms;
    return std::unique_ptr<RouteTarget>(std::move(inner));
#else
    return std::unique_ptr<RouteTarget>(new SendThreadTarget(std::move(inner), limit_ms));
#endif
}

static long ms_since(std::chrono::steady_clock::time_point t0)
{
    return (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
}

static void test_stuck_write_marks_output_lost_once()
{
    SendGate::get().resume();
    clear_send_stall();
    const uint64_t stalls0 = send_stall_count();
    std::unique_ptr<StallTarget> st(new StallTarget());
    StallTarget* dev = st.get();
    dev->block_at = 3;
    std::atomic<bool> destroyed{false}, in_write_at_death{false};
    dev->destroyed = &destroyed;
    dev->destroyed_in_write = &in_write_at_death;
    std::unique_ptr<RouteTarget> t = threaded(std::move(st));
    RouteTarget* raw = t.get();
    std::unique_ptr<BatchingOutput> out(new BatchingOutput(std::move(t)));
    CHECK(out->open(0).ok());
    CHECK(out->send_short(pack(0x90, 60, 100)).ok());
    CHECK(out->send_short(pack(0x90, 61, 100)).ok());
    CHECK(out->send_short(pack(0x90, 62, 100)).ok());
    const auto t0 = std::chrono::steady_clock::now();
    OutputStatus bad = out->send_short(pack(0x90, 63, 100));
    const long ms = ms_since(t0);
    std::printf("  stuck write returned after %ld ms\n", ms);
    CHECK(ms >= 1900 && ms < 2600);
    CHECK(!bad.ok());
    CHECK(bad.message == kStuckWriteText);
    CHECK(send_stall_count() == stalls0 + 1);
    CHECK(take_send_stall());
    CHECK(!take_send_stall());
    std::string err;
    const uint8_t b[3] = {0x90, 64, 100};
    const auto t1 = std::chrono::steady_clock::now();
    CHECK(!raw->write(b, 3, err));
    CHECK(!raw->write(b, 3, err));
    CHECK(ms_since(t1) < 100);
#ifndef MIDIBN_BTSTUCK_UNDO
    CHECK(static_cast<SendThreadTarget*>(raw)->refused() == 2);
#endif
    CHECK(send_stall_count() == stalls0 + 1);
    CHECK(!raw->is_open());
    {
        std::lock_guard<std::mutex> g(dev->m);
        CHECK(dev->got.size() == 3 || dev->got.size() == 4);   // the stuck one may land late, never out of order
        for (size_t i = 0; i < 3 && i < dev->got.size(); ++i) CHECK(dev->got[i][1] == 60 + (int)i);
    }
    const auto t2 = std::chrono::steady_clock::now();
    out->release_target();
    CHECK(ms_since(t2) < 700);
    CHECK(dev->releases.load() == 0);
    out.reset();
    for (int i = 0; i < 800 && !destroyed.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(destroyed.load() && !in_write_at_death.load() && !dev->overlap.load());
    clear_send_stall();
}

// the output comes back by itself when the stuck write returns successfully; first only the releases that
// were refused during the stall go out (note-offs of sounding keys and sustain-pedal up), then normal sends resume.
#ifndef MIDIBN_BTSTUCK_UNDO
static bool wait_until_not_lost(SendThreadTarget* t, int max_ms)
{
    for (int i = 0; i < max_ms / 10 && t->lost(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return !t->lost();
}

static bool wait_until_lost(SendThreadTarget* t, int max_ms)
{
    for (int i = 0; i < max_ms / 10 && !t->lost(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return t->lost();
}

static bool w3(RouteTarget* t, int a, int b, int c)
{
    std::string e;
    const uint8_t m[3] = {(uint8_t)a, (uint8_t)b, (uint8_t)c};
    return t->write(m, 3, e);
}

static bool got_is(StallTarget* dev, size_t i, const std::vector<uint8_t>& want)
{
    std::lock_guard<std::mutex> g(dev->m);
    return i < dev->got.size() && dev->got[i] == want;
}

static void test_recovered_output_sends_only_the_owed_releases_first(int limit_ms, int block_ms)
{
    SendGate::get().resume();
    clear_send_stall();
    const uint64_t stalls0 = send_stall_count(), rec0 = send_recovery_count();
    std::unique_ptr<StallTarget> st(new StallTarget());
    StallTarget* dev = st.get();
    dev->block_ms = block_ms;
    SendThreadTarget* t = new SendThreadTarget(std::move(st), limit_ms);
    std::unique_ptr<RouteTarget> own(t);
    std::string err;
    CHECK(t->open(0, err));
    CHECK(w3(t, 0x90, 60, 100));    // sounding
    CHECK(w3(t, 0x90, 61, 100));    // sounding
    CHECK(w3(t, 0x91, 40, 100));    // sounding on channel 2
    CHECK(w3(t, 0x90, 62, 100));
    CHECK(w3(t, 0x80, 62, 0));      // released before the stall: not owed
    CHECK(w3(t, 0xB0, 64, 127));    // sustain down on channel 1
    dev->block_at = dev->writes.load();
    CHECK(!w3(t, 0x90, 70, 100));   // the stuck write (it lands when it returns)
    CHECK(t->lost());
    CHECK(take_send_stall());
    // refused during the stall
    CHECK(!w3(t, 0x80, 60, 0));
    CHECK(!w3(t, 0x80, 61, 0));
    CHECK(!w3(t, 0x80, 99, 0));     // never sounding: no release
    CHECK(!w3(t, 0x80, 62, 0));     // already released: no release
    CHECK(!w3(t, 0x90, 55, 100));   // a note-on is simply lost, so no release for it either
    CHECK(!w3(t, 0x80, 55, 0));
    CHECK(!w3(t, 0x81, 40, 0));
    CHECK(!w3(t, 0xB0, 64, 0));     // pedal up
    CHECK(!w3(t, 0xB1, 64, 0));     // channel 2's pedal was never down: no release
    CHECK(!w3(t, 0x80, 70, 0));     // the key of the stuck write (it sounds once the write lands)
    CHECK(t->refused() >= 9);
    CHECK(wait_until_not_lost(t, block_ms + 2000));
    CHECK(take_send_recovery());
    CHECK(!take_send_recovery());
    CHECK(send_recovery_count() == rec0 + 1);
    CHECK(t->is_open());
    CHECK(w3(t, 0x90, 72, 100));    // normal sends resume
    // the device got: the 6 earlier writes, the stuck one, then ONE owed-releases write, then the new note
    {
        std::lock_guard<std::mutex> g(dev->m);
        CHECK(dev->got.size() == 9);
    }
    CHECK(got_is(dev, 6, std::vector<uint8_t>{0x90, 70, 100}));
    const uint8_t owed[] = {0x80, 60, 0, 0x80, 61, 0, 0x80, 70, 0, 0x81, 40, 0, 0xB0, 64, 0};
    CHECK(got_is(dev, 7, std::vector<uint8_t>(owed, owed + sizeof owed)));
    CHECK(got_is(dev, 8, std::vector<uint8_t>{0x90, 72, 100}));
    CHECK(t->releases_sent() == 5);
    CHECK(send_stall_count() == stalls0 + 1);
    clear_send_stall();
    own.reset();
}

static void test_second_stall_also_recovers_and_all_notes_off_is_owed()
{
    SendGate::get().resume();
    clear_send_stall();
    const uint64_t rec0 = send_recovery_count();
    std::unique_ptr<StallTarget> st(new StallTarget());
    StallTarget* dev = st.get();
    dev->block_ms = 700;
    SendThreadTarget* t = new SendThreadTarget(std::move(st), 200);
    std::unique_ptr<RouteTarget> own(t);
    std::string err;
    CHECK(t->open(0, err));
    CHECK(w3(t, 0x90, 60, 100));
    dev->block_at = dev->writes.load();
    CHECK(!w3(t, 0x90, 61, 100));
    CHECK(wait_until_not_lost(t, 3000));
    CHECK(take_send_recovery());
    CHECK(t->releases_sent() == 0);          // nothing was refused that held a key
    // second stall: a note sounds, then the stuck write, then Stop's all-notes-off is refused
    CHECK(w3(t, 0x92, 64, 100));
    dev->block_at2 = dev->writes.load();
    CHECK(!w3(t, 0x92, 65, 100));
    CHECK(wait_until_lost(t, 100));
    CHECK(!w3(t, 0xB2, 123, 0));             // all notes off, refused
    CHECK(!w3(t, 0xB0, 123, 0));             // channel 1 has keys 60 and 61 sounding
    CHECK(wait_until_not_lost(t, 3000));
    CHECK(send_recovery_count() == rec0 + 2);
    size_t n;
    { std::lock_guard<std::mutex> g(dev->m); n = dev->got.size(); }
    CHECK(n >= 3);
    // the last write is the owed releases: channel 1 keys 60 and 61, channel 3 keys 64 and 65, in channel then key order
    const uint8_t owed[] = {0x80, 60, 0, 0x80, 61, 0, 0x82, 64, 0, 0x82, 65, 0};
    CHECK(got_is(dev, n - 1, std::vector<uint8_t>(owed, owed + sizeof owed)));
    CHECK(t->releases_sent() == 4);
    {   // no all-notes-off (controller 123 or 120) was ever sent
        std::lock_guard<std::mutex> g(dev->m);
        for (size_t i = 0; i < dev->got.size(); ++i)
            CHECK(!(dev->got[i].size() >= 3 && (dev->got[i][0] & 0xF0) == 0xB0 && (dev->got[i][1] == 123 || dev->got[i][1] == 120)));
    }
    clear_send_stall();
    own.reset();
}

// the FM-1 over Bluetooth switched off, on, off again): the native side of every switch-off. Two stuck-write
// losses on one output each set the stall mark once and each recover by themselves; a third switch-off that Android ends as a
// closed connection passes its own error on and leaves no stall mark (the player then checks the Bluetooth device itself,
// RouteCatalog.outputUnplugged, CatalogHostTest case 10); the output opened again afterwards (the player's return) starts
// clean, and its first stuck write is reported exactly like the first one.
static void test_every_switch_off_is_reported_like_the_first()
{
    SendGate::get().resume();
    clear_send_stall();
    const uint64_t stalls0 = send_stall_count(), rec0 = send_recovery_count();
    std::unique_ptr<StallTarget> st(new StallTarget());
    StallTarget* dev = st.get();
    dev->block_ms = 600;
    SendThreadTarget* t = new SendThreadTarget(std::move(st), 200);
    std::unique_ptr<RouteTarget> own(t);
    std::string err;
    CHECK(t->open(0, err));
    for (int round = 0; round < 2; ++round) {   // switch-offs 1 and 2: stuck writes, each followed by the device's return
        CHECK(w3(t, 0x90, 60 + round, 100));
        if (round == 0) dev->block_at = dev->writes.load(); else dev->block_at2 = dev->writes.load();
        err.clear();
        const uint8_t m[3] = {0x90, (uint8_t)(70 + round), 100};
        CHECK(!t->write(m, 3, err));
        CHECK(err == kStuckWriteText);
        CHECK(t->lost() && !t->is_open());
        CHECK(send_stall_count() == stalls0 + 1 + round);
        CHECK(take_send_stall());                 // the player asks once: red entry
        CHECK(!take_send_stall());
        CHECK(wait_until_not_lost(t, 3000));
        CHECK(take_send_recovery());              // back by itself
        CHECK(!take_send_recovery());
        CHECK(send_recovery_count() == rec0 + 1 + round);
        CHECK(t->is_open());
        CHECK(w3(t, 0x80, 60 + round, 0));        // plays on
    }
    // switch-off 3: Android closes the connection instead of keeping the write
    dev->fail_from = dev->writes.load();
    err.clear();
    const uint8_t m[3] = {0x90, 80, 100};
    CHECK(!t->write(m, 3, err));
    CHECK(err == kClosedText);                    // its own sentence, not the stuck one
    CHECK(!take_send_stall());                    // no stale mark: the catalog's Bluetooth check decides (red, not the box)
    CHECK(!t->lost());
    CHECK(send_stall_count() == stalls0 + 2);
    own.reset();
    // the player's return opens the device again: a new target; a stall of the old one must not count for it
    clear_send_stall();
    std::unique_ptr<StallTarget> st2(new StallTarget());
    StallTarget* dev2 = st2.get();
    dev2->block_ms = 600;
    SendThreadTarget* t2 = new SendThreadTarget(std::move(st2), 200);
    std::unique_ptr<RouteTarget> own2(t2);
    CHECK(t2->open(0, err));
    CHECK(!take_send_stall());
    CHECK(w3(t2, 0x90, 60, 100));
    dev2->block_at = dev2->writes.load();
    err.clear();
    CHECK(!w3(t2, 0x90, 61, 100));                // switch-off 4: stuck again, reported like the first
    CHECK(t2->lost());
    CHECK(take_send_stall());
    CHECK(send_stall_count() == stalls0 + 3);
    CHECK(wait_until_not_lost(t2, 3000));
    CHECK(take_send_recovery());
    CHECK(send_recovery_count() == rec0 + 3);
    clear_send_stall();
    own2.reset();
}

// Stop's note-off, handed over without a wait while a write is stuck, is not lost when the device comes back.
static void test_handed_over_release_survives_recovery_in_order()
{
    SendGate::get().resume();
    clear_send_stall();
    std::unique_ptr<StallTarget> st(new StallTarget());
    StallTarget* dev = st.get();
    dev->block_ms = 1500;   // limit 400 ms: wide margins for a busy phone on both sides of the limit
    SendThreadTarget* t = new SendThreadTarget(std::move(st), 400);
    std::unique_ptr<RouteTarget> own(t);
    std::string err;
    CHECK(t->open(0, err));
    CHECK(w3(t, 0x90, 60, 100));
    dev->block_at = dev->writes.load();
    std::atomic<int> blocked_result{-1};
    std::thread blocker([t, &blocked_result] { blocked_result = w3(t, 0x90, 61, 100) ? 1 : 0; });   // the stuck write, from another thread
    for (int i = 0; i < 300 && !dev->in_write.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(dev->in_write.load());                            // the write is inside the device now
    t->release_sender();                                    // Stop: nothing waits any more
    CHECK(w3(t, 0x80, 60, 0));                              // handed over, returns true at once
    CHECK(w3(t, 0xB0, 7, 90));                              // also handed over: not a release, so only the hand-over sends it
    // the stuck write's caller is let go by Stop too; it is joined before resume_sender so this does not
    // depend on which thread the scheduler runs first (G6, 12-11: when it ran late, it waited on after resume and marked
    // the output lost itself; when it ran early, nothing marked it and the new note below was the one refused).
    blocker.join();
    CHECK(blocked_result.load() == 1);
    CHECK(!t->lost());                                      // nobody waited: not marked yet
    t->resume_sender();
    // Playing again while the device is still stuck: this caller waits up to the limit, the output is marked lost and
    // the note is refused (never sent; its slot is dropped when the device returns).
    CHECK(!w3(t, 0x90, 62, 100));
    CHECK(t->lost());
    CHECK(wait_until_not_lost(t, 3000));                    // the stuck write returned: back by itself
    CHECK(w3(t, 0x90, 80, 100));
    size_t n;
    { std::lock_guard<std::mutex> g(dev->m); n = dev->got.size(); }
    CHECK(n >= 5);
    CHECK(got_is(dev, n - 3, std::vector<uint8_t>{0x80, 60, 0}));   // the handed-over commands went out in order, then new sends
    CHECK(got_is(dev, n - 2, std::vector<uint8_t>{0xB0, 7, 90}));
    CHECK(got_is(dev, n - 1, std::vector<uint8_t>{0x90, 80, 100}));
    {   // the refused note never reached the device
        std::lock_guard<std::mutex> g(dev->m);
        for (size_t i = 0; i < dev->got.size(); ++i) CHECK(!(dev->got[i].size() >= 2 && dev->got[i][1] == 62));
    }
    clear_send_stall();
    own.reset();
}
#endif

static void test_stop_ends_the_wait_and_keeps_order()
{
    SendGate::get().resume();
    clear_send_stall();
    const uint64_t stalls0 = send_stall_count();
    std::unique_ptr<StallTarget> st(new StallTarget());
    StallTarget* dev = st.get();
    dev->block_at = 1;
    dev->block_ms = 1500;
    std::atomic<bool> destroyed{false}, in_write_at_death{false};
    dev->destroyed = &destroyed;
    dev->destroyed_in_write = &in_write_at_death;
    std::shared_ptr<BatchingOutput> out(new BatchingOutput(threaded(std::move(st), 4000)));
    CHECK(out->open(0).ok());
    CHECK(out->send_short(pack(0x90, 60, 100)).ok());
    std::atomic<long> engine_ms{-1};
    std::atomic<bool> engine_ok{false};
    std::thread engine([out, &engine_ms, &engine_ok] {
        const auto t0 = std::chrono::steady_clock::now();
        engine_ok = out->send_short(pack(0x90, 61, 100)).ok();
        engine_ms = ms_since(t0);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto tr = std::chrono::steady_clock::now();
    out->release_blocked_sender();
    for (int i = 0; i < 400 && engine_ms.load() < 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    const long freed = ms_since(tr);
    std::printf("  engine freed %ld ms after the release\n", freed);
    CHECK(engine_ms.load() >= 0 && freed < 400);
    engine.join();
    CHECK(engine_ok.load());
    const auto t1 = std::chrono::steady_clock::now();
    CHECK(out->send_short(pack(0x80, 61, 0)).ok());
    CHECK(out->send_short(pack(0xB0, 123, 0)).ok());
    CHECK(ms_since(t1) < 50);
    out->resume_blocked_sender();
    SendGate::get().resume();
    for (int i = 0; i < 400 && dev->writes.load() < 4; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    {
        std::lock_guard<std::mutex> g(dev->m);
        CHECK(dev->got.size() == 4);
        if (dev->got.size() == 4) {
            CHECK(dev->got[0][1] == 60 && dev->got[1][1] == 61 && dev->got[1][0] == 0x90);
            CHECK(dev->got[2][0] == 0x80 && dev->got[3][0] == 0xB0 && dev->got[3][1] == 123);
        }
    }
    CHECK(send_stall_count() == stalls0);
    CHECK(out->send_short(pack(0x90, 65, 100)).ok());
    out.reset();
    for (int i = 0; i < 300 && !destroyed.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(destroyed.load() && !in_write_at_death.load());
}

struct NopTarget : RouteTarget {
    bool opened = false;
    const char* name() const override { return "nop"; }
    bool open(uint32_t, std::string&) override { opened = true; return true; }
    void close() override { opened = false; }
    bool is_open() const override { return opened; }
    bool write(const uint8_t*, size_t, std::string&) override { return true; }
};

static void bench_report(const char* what, std::vector<double>& us)
{
    std::sort(us.begin(), us.end());
    std::printf("  BENCH %s: median %.2f us, p99 %.2f us\n", what, us[us.size() / 2], us[us.size() * 99 / 100]);
}

static void bench_send_thread()
{
    for (int threaded_run = 0; threaded_run < 2; ++threaded_run) {
        std::unique_ptr<RouteTarget> t(new NopTarget());
        if (threaded_run) t.reset(new SendThreadTarget(std::unique_ptr<RouteTarget>(new NopTarget())));
        std::string err;
        t->open(0, err);
        const uint8_t one[3] = {0x90, 60, 100};
        uint8_t burst[96];
        for (int i = 0; i < 32; ++i) { burst[i * 3] = 0x90; burst[i * 3 + 1] = (uint8_t)i; burst[i * 3 + 2] = 100; }
        for (int w = 0; w < 2000; ++w) t->write(one, 3, err);   // warm up
        std::vector<double> single, bursts;
        for (int i = 0; i < 20000; ++i) {
            const auto a = std::chrono::steady_clock::now();
            t->write(one, 3, err);
            single.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count());
        }
        for (int i = 0; i < 20000; ++i) {
            const auto a = std::chrono::steady_clock::now();
            t->write(burst, 96, err);
            bursts.push_back(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count());
        }
        std::printf(" %s\n", threaded_run ? "with sending thread" : "direct");
        bench_report("one 3-byte write", single);
        bench_report("one 96-byte burst write", bursts);
    }
}

// ---------------------------------------------------------------------------------------- the group hand-over
// The group form must give exactly what one try_send_short per message gives: the same bytes in the same writes, the same
// failure at the same message.
static uint32_t send_one_by_one(BatchingOutput& out, const std::vector<uint32_t>& msgs, OutputStatus& failure)
{
    for (size_t i = 0; i < msgs.size(); ++i)
        if (!out.try_send_short(msgs[i], failure)) return static_cast<uint32_t>(i);
    return static_cast<uint32_t>(msgs.size());
}

static std::vector<uint32_t> mixed_messages(size_t count)
{
    std::vector<uint32_t> m;
    for (size_t i = 0; i < count; ++i) {
        switch (i % 5) {
        case 0: m.push_back(pack(0x90 | (i % 16), i % 128, 100)); break;
        case 1: m.push_back(pack(0x80 | (i % 16), i % 128, 0)); break;
        case 2: m.push_back(pack(0xC0 | (i % 16), i % 128, 0)); break;   // two bytes
        case 3: m.push_back(0xF8); break;                                // one byte
        default: m.push_back(pack(0xB0 | (i % 16), 7, i % 128)); break;
        }
    }
    return m;
}

// events per second through BatchingOutput (no-op target), single sends against groups; only with MIDIBN_GROUP_BENCH set
static void bench_group_speed()
{
    if (!std::getenv("MIDIBN_GROUP_BENCH")) return;
    const size_t N = 1000000;
    std::vector<uint32_t> msgs;
    for (size_t i = 0; i < N; ++i) msgs.push_back(0x90u | static_cast<uint32_t>(i % 16) | (static_cast<uint32_t>(60 + i % 40) << 8) | (100u << 16));
    for (int rep = 0; rep < 3; ++rep) {
        for (int mode = 0; mode < 4; ++mode) {
            const size_t piece = mode == 0 ? 1 : mode == 1 ? 8 : mode == 2 ? 16 : 64;
            BatchingOutput out(std::unique_ptr<RouteTarget>(new NopTarget()));
            out.open(0);
            out.begin_send_batch();
            OutputStatus f;
            const auto a = std::chrono::steady_clock::now();
            if (mode == 0) { for (size_t i = 0; i < N; ++i) out.try_send_short(msgs[i], f); }
            else for (size_t at = 0; at < N; at += piece) { uint32_t pr = 0; out.try_send_short_group(&msgs[at], static_cast<uint32_t>(std::min(piece, N - at)), pr, f); }
            const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
            out.end_send_batch();
            std::printf("GROUPBENCH rep %d %s: %.0f events/s (%.1f ns/event)\n", rep, mode == 0 ? "single" : mode == 1 ? "group8" : mode == 2 ? "group16" : "group64", N / s, s * 1e9 / N);
        }
    }
}

static void test_group_hand_over()
{
    const std::vector<uint32_t> msgs = mixed_messages(1500);
    for (int batched = 0; batched < 2; ++batched) {
        Rig single, group;
        CHECK(single.out->open(0).ok() && group.out->open(0).ok());
        CHECK(group.out->takes_short_groups());
        if (batched) { single.out->begin_send_batch(); group.out->begin_send_batch(); }
        OutputStatus fs, fg;
        CHECK(send_one_by_one(*single.out, msgs, fs) == msgs.size());
        uint32_t processed = 0;
        // in pieces of different sizes, as the engine's groups come
        size_t at = 0, piece = 2;
        bool all = true;
        while (at < msgs.size()) {
            const size_t n = std::min(piece, msgs.size() - at);
            processed = 0;
            all = group.out->try_send_short_group(&msgs[at], static_cast<uint32_t>(n), processed, fg) && processed == n && all;
            at += n;
            piece = piece * 3 % 997 + 2;
        }
        CHECK(all);
        if (batched) { single.out->end_send_batch(); group.out->end_send_batch(); }
        CHECK(single.fake->writes == group.fake->writes);
        CHECK(single.out->write_count() == group.out->write_count());
        CHECK(batched ? group.fake->writes.size() < 10 : group.fake->writes.size() == msgs.size());
    }

    // a message that cannot be sent: the group stops there with the same failure as the single send
    {
        std::vector<uint32_t> bad = mixed_messages(20);
        bad[7] = 0xF0;
        Rig single, group;
        single.out->open(0); group.out->open(0);
        single.out->begin_send_batch(); group.out->begin_send_batch();
        OutputStatus fs, fg;
        const uint32_t at = send_one_by_one(*single.out, bad, fs);
        uint32_t processed = 0;
        CHECK(!group.out->try_send_short_group(bad.data(), 20, processed, fg));
        CHECK(at == 7 && processed == 7 && fs.kind == fg.kind && fs.message == fg.message);
        single.out->end_send_batch(); group.out->end_send_batch();
        CHECK(single.fake->writes == group.fake->writes);
    }

    // the device fails at its second write (a flush inside the group): same message, same failure, same bytes written
    {
        const std::vector<uint32_t> many = mixed_messages(900);
        Rig single, group;
        single.out->open(0); group.out->open(0);
        single.fake->fail_after_writes = 1; group.fake->fail_after_writes = 1;
        single.out->begin_send_batch(); group.out->begin_send_batch();
        OutputStatus fs, fg;
        const uint32_t at = send_one_by_one(*single.out, many, fs);
        uint32_t processed = 0;
        CHECK(!group.out->try_send_short_group(many.data(), 900, processed, fg));
        CHECK(at < 900 && processed == at && fs.message == fg.message && fg.message == "Fake device unplugged.");
        CHECK(single.fake->writes == group.fake->writes && group.fake->writes.size() == 1);
        // later groups report the kept failure at once
        processed = 0;
        OutputStatus again;
        CHECK(!group.out->try_send_short_group(many.data(), 2, processed, again) && processed == 0 && again.message == fg.message);
    }

    // not open, and lost: nothing is taken
    {
        Rig r;
        uint32_t processed = 0;
        OutputStatus f;
        const uint32_t two[2] = {pack(0x90, 60, 1), pack(0x80, 60, 0)};
        CHECK(!r.out->try_send_short_group(two, 2, processed, f) && processed == 0 && f.kind == platform::OutputErrorKind::InvalidOperation);
        r.out->open(0);
        r.out->set_lost("Gone.");
        CHECK(!r.out->try_send_short_group(two, 2, processed, f) && processed == 0 && f.message == "Gone." && r.fake->writes.empty());
    }

    // release_target while a group is inside slow writes: its close request makes the group stop at its next message
    // (processed < count, the result true), and the close is done when the group lets go of the lock, as between single sends
    {
        Rig r;
        r.out->open(0);
        r.fake->nanoseconds_per_byte = 40000000;   // 120 ms per three-byte write (not in a batch: one write per message)
        std::vector<uint32_t> notes;
        for (int i = 0; i < 20; ++i) notes.push_back(pack(0x90, 40 + i, 90));
        uint32_t processed = 0;
        OutputStatus f;
        bool ok = false;
        std::thread sender([&] { ok = r.out->try_send_short_group(notes.data(), 20, processed, f); });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        r.out->release_target();   // (true or false: the panic write of the close below is slow on this device too)
        sender.join();
        CHECK(ok && processed >= 1 && processed < 20);
        // the close was done right after the group (open() closed once too), with its panic messages as the one extra write
        CHECK(!r.out->is_open() && r.fake->close_calls >= 2 && r.fake->writes.size() == processed + 1);
        OutputStatus later;
        CHECK(!r.out->try_send_short(notes[0], later) && later.kind == platform::OutputErrorKind::InvalidOperation);
    }

    // the player's output passes it on
    {
        set_current_route_output(nullptr);
        std::shared_ptr<FakeCatalog> cat(new FakeCatalog());
        RoutedOutput out(cat);
        CHECK(!out.takes_short_groups());
        uint32_t processed = 0;
        OutputStatus f;
        CHECK(!out.try_send_short_group(msgs.data(), 3, processed, f) && processed == 0 && !f.ok());
        out.enumerate();
        CHECK(out.open(RoutedOutput::make_id(0, 0)).ok() && out.takes_short_groups());
        out.begin_send_batch();
        CHECK(out.try_send_short_group(msgs.data(), 5, processed, f) && processed == 5);
        out.end_send_batch();
        CHECK(cat->target && cat->target->all_bytes().size() == 3 + 3 + 2 + 1 + 3);
        out.close();
        CHECK(!out.takes_short_groups());
        set_current_route_output(nullptr);
    }
}

// a target with a separate connection for MIDI In (the MIDIBottleneck Synth app) plays what arrives there at once, while
// the song's messages wait for their time. So everything a played key depends on must take the live connection too (System Exclusive),
// and the panic, which is for the song's notes as well, must follow the song's messages, not overtake them after a played key.
static bool g_live_now = false;
static void test_live_system_exclusive_and_panic_take_the_right_connection()
{
    set_route_live_send_query([]() { return g_live_now; });
    const std::vector<uint8_t> gm = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
    Rig r;
    r.out->open(0);
    CHECK(r.out->send_short(pack(0x90, 60, 100)).ok());          // the song
    g_live_now = true;
    CHECK(r.out->send_long(sysex(0xF0, gm)).ok());               // MIDI In: a GM reset, then a program change
    CHECK(r.out->send_short(pack(0xC0, 5, 0)).ok());
    g_live_now = false;
    CHECK(r.out->send_long(sysex(0xF0, gm)).ok());               // the song's own System Exclusive stays with the song
    CHECK((r.fake->live == std::vector<bool>{false, true, true, false}));
    CHECK(r.fake->writes.size() == 4 && r.fake->writes[1].size() == 6 && r.fake->writes[1][0] == 0xF0);

    g_live_now = true;
    CHECK(r.out->send_short(pack(0x90, 64, 100)).ok());          // the last message before Stop is a played key
    g_live_now = false;
    CHECK(r.out->panic().ok());
    CHECK(r.fake->live.size() == 6 && r.fake->live[4] && !r.fake->live[5]);
    set_route_live_send_query(nullptr);
}

int main()
{
    test_live_system_exclusive_and_panic_take_the_right_connection();
    test_group_hand_over();
    test_stuck_write_marks_output_lost_once();
#ifndef MIDIBN_BTSTUCK_UNDO
    test_recovered_output_sends_only_the_owed_releases_first(2000, 5000);   // the real 2 s limit, a write stuck for 5 s
    test_recovered_output_sends_only_the_owed_releases_first(200, 700);
    test_second_stall_also_recovers_and_all_notes_off_is_owed();
    test_handed_over_release_survives_recovery_in_order();
    test_every_switch_off_is_reported_like_the_first();
#endif
    test_stop_ends_the_wait_and_keeps_order();
    bench_send_thread();
    bench_group_speed();
    test_release_target_waits_for_a_send_in_progress();
    test_release_target_gives_up_after_500ms_behind_a_stuck_write();
    test_output_outlives_every_reference_while_a_write_is_stuck();
    test_release_target_leaves_send_gate_armed_for_the_next_write();
    test_close_and_open_against_a_burst_of_sends();
    test_routed_output_close_races_sends();
    test_slow_device_gets_smaller_writes();
    test_routed_output();
    test_port_released_when_route_closes();
    test_port_never_held_twice_over_many_reopens();
    test_write_trace();
    test_encoding();
    test_open_close();
    test_unbatched_one_write_each();
    test_batching();
    test_big_burst_splits_on_message_boundaries();
    test_sysex();
    test_reset_and_panic();
    test_failures();
    test_dense_file_write_count();
    if (g_failures == 0) {
        std::printf("RESULT: PASS (%d checks)\n", g_checks);
        return 0;
    }
    std::printf("RESULT: FAIL (%d of %d checks)\n", g_failures, g_checks);
    return 1;
}

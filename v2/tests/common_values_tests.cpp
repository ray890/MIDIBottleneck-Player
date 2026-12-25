// the lists of common values of the synth panels' number boxes (midibn/app/common_values.h).
// Checks the lists (ascending, inside the box's range, the default marked once, the value in use marked only when it is not
// listed), the text a picked entry puts into its box, and that the base values are the same as the Android player's
// (argv[1] = android/words/src/main/java/org/midibottleneck/words/CommonValues.java; skipped when not given).
// Exit code 0 when every check passes.
#include "midibn/app/common_values.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace midibn::app;

namespace {

int g_checks = 0, g_failures = 0;

void check(bool ok, const std::string& what)
{
    ++g_checks;
    if (!ok) { ++g_failures; std::printf("FAIL %s\n", what.c_str()); }
}

std::string labels(const std::vector<CommonEntry>& l)
{
    std::string s;
    for (const CommonEntry& e : l) s += e.label + "|";
    return s;
}

bool ascending(const std::vector<CommonEntry>& l)
{
    for (size_t i = 1; i < l.size(); ++i) if (l[i].value <= l[i - 1].value) return false;
    return true;
}

int count(const std::string& all, const std::string& part)
{
    int n = 0;
    for (size_t at = all.find(part); at != std::string::npos; at = all.find(part, at + part.size())) ++n;
    return n;
}

// "private static final long[] VOICES = { 16, 32 };" -> {16, 32}; empty when the name is not found.
std::vector<int64_t> java_array(const std::string& source, const std::string& name)
{
    std::vector<int64_t> out;
    const size_t at = source.find("long[] " + name + " = {");
    if (at == std::string::npos) return out;
    const size_t open = source.find('{', at), close = source.find('}', at);
    std::istringstream in(source.substr(open + 1, close - open - 1));
    std::string item;
    while (std::getline(in, item, ',')) out.push_back(std::stoll(item));
    return out;
}

} // namespace

int main(int argc, char** argv)
{
    // ---- the lists (the same cases as the Android host test)
    auto eb = common_values(CommonBox::EventBufferSize, 1, 2000000000, 4096, 4096);
    check(labels(eb) == "512|1,024|4,096 (default)|16,384|65,536|262,144|", "event buffer sizes: " + labels(eb));
    check(ascending(eb) && common_index_of(eb, 4096) == 2 && common_index_of(eb, 5) == -1, "ascending, the entry in use is found");
    auto cur = common_values(CommonBox::EventBufferSize, 1, 2000000000, 4096, 5000);
    check(labels(cur) == "512|1,024|4,096 (default)|5,000 (current)|16,384|65,536|262,144|", "a value in use that is not listed is added and marked: " + labels(cur));
    auto curListed = common_values(CommonBox::EventBufferSize, 1, 2000000000, 4096, 16384);
    check(count(labels(curListed), "(current)") == 0 && curListed.size() == eb.size(), "a listed value in use is not marked and not repeated");
    check(count(labels(eb), "(default)") == 1 && count(labels(eb), "(current)") == 0, "the default in use shows only (default)");
    auto ext = common_values(CommonBox::EventBufferSize, 1, 2000000000, 4096, 2);   // sizes 1 and 2 are extreme
    check(labels(ext) == "2 (extreme) (current)|512|1,024|4,096 (default)|16,384|65,536|262,144|", "an extreme size in use says (extreme): " + labels(ext));
    // the largest size on a small computer: only sizes the computer allows are offered
    auto small = common_values(CommonBox::EventBufferSize, 1, 20000, 4096, 4096);
    check(labels(small) == "512|1,024|4,096 (default)|16,384|", "sizes above the computer's largest are left out: " + labels(small));

    auto q = common_values(CommonBox::SynthQueueSize, 64, 400000, 380000, 380000);
    check(labels(q) == "1,000|6,000|20,000|100,000|380,000 (default)|400,000|", "queue sizes with the PC's default: " + labels(q));

    auto v = common_values(CommonBox::VoiceLimit, 1, 256, 64, 100);
    check(labels(v) == "16|32|64 (default)|100 (current)|128|256|", "voices stop at the maximum: " + labels(v));

    auto rv = common_values(CommonBox::ReverbAmount, 0, 100, -1, 85);
    check(labels(rv) == "0|25|50|75|85 (current)|100|", "reverb amount has no default to mark: " + labels(rv));

    auto st = common_values(CommonBox::EventBufferStepUs, 500, 50000, 1000, 1830);
    check(labels(st) == "0.50 ms|1 ms (default)|1.83 ms (current)|2 ms|5 ms|10 ms|20 ms|50 ms|", "steady step is listed in milliseconds: " + labels(st));

    // ---- what a pick puts into the box (the box then validates it as typed text)
    check(common_value_box_text(CommonBox::EventBufferSize, 262144) == "262144", "a size is plain digits (the box skips separators anyway)");
    check(common_value_box_text(CommonBox::EventBufferStepUs, 500) == "0.50" && common_value_box_text(CommonBox::EventBufferStepUs, 1000) == "1"
              && common_value_box_text(CommonBox::EventBufferStepUs, 50000) == "50" && common_value_box_text(CommonBox::EventBufferStepUs, 2000) == "2",
        "a step is milliseconds as the box writes them");
    for (int64_t us : { 500, 1000, 2000, 5000, 10000, 20000, 50000 }) {   // the box accepts a step from 0.5 to 50 ms
        const double ms = std::stod(common_value_box_text(CommonBox::EventBufferStepUs, us));
        check(ms >= 0.5 && ms <= 50.0 && static_cast<int64_t>(ms * 1000.0 + 0.5) == us, "the step " + std::to_string(us) + " us survives the box's own parsing");
    }

    // ---- the main windows' boxes
    auto tp = common_values(CommonBox::TempoPercent, 10, 400, 100, 100);
    check(labels(tp) == "50|75|90|100 (default)|110|125|150|200|", "tempo list: " + labels(tp));
    auto ql = common_values(CommonBox::QueueLength, 1, 1000000, 2000, 2000);
    check(labels(ql) == "100|500|2,000 (default)|10,000|100,000|", "queue length list: " + labels(ql));
    auto qw = common_values(CommonBox::QueueWaitUs, 1, 1800000000, 1000000, 250000);
    check(labels(qw) == "10,000|50,000|100,000|250,000 (current)|500,000|1,000,000 (default)|5,000,000|", "queue waiting-time list: " + labels(qw));
    auto qp = common_values(CommonBox::QueuePolyphony, 1, 128, 128, 128);
    check(labels(qp) == "16|32|64|128 (default)|", "polyphony list stops at the box's maximum: " + labels(qp));
    auto br = common_values(CommonBox::ProcessingBitrate, 1, 100000000, 31250, 31250);
    check(labels(br) == "31,250 (default)|62,500|125,000|250,000|500,000|1,000,000|10,000,000|", "bitrate list: " + labels(br));
    auto ev = common_values(CommonBox::ProcessingEventsPerSecond, 0, 9999999, -1, 3000);
    check(count(labels(ev), "(default)") == 0 && count(labels(ev), "3,000 (current)") == 1, "events per second has no default: " + labels(ev));
    // Note starts/sec gets the default 100 from the controller; the polyphony list has nothing above the box's 128
    auto ns = common_values(CommonBox::ProcessingEventsPerSecond, 0, 9999999, 100, 100);
    check(labels(ns) == "100 (default)|1,000|5,000|10,000|20,000|50,000|100,000|500,000|", "note starts per second list: " + labels(ns));
    auto qpWide = common_values(CommonBox::QueuePolyphony, 1, 100000, 128, 128);
    check(labels(qpWide) == "16|32|64|128 (default)|", "polyphony base list ends at 128: " + labels(qpWide));
    auto pm = common_values(CommonBox::ProcessingMicroseconds, 0, 1000000, 100, 100);
    check(labels(pm) == "10|50|100 (default)|500|1,000|5,000|10,000|", "processing time list: " + labels(pm));
    check(common_value_box_text(CommonBox::QueueWaitUs, 500000) == "500000" && common_value_box_text(CommonBox::TempoPercent, 150) == "150", "a pick's text is the plain number");
    // (owner, 12-10: "Add 125ms to the allowance choices, and make it the default"): 125 ms is listed and marked; None and 5 ms stay
    auto al = common_values(CommonBox::OutputPacedAllowanceUs, 0, 1000000, 125000, 125000);
    check(labels(al) == "0 (None)|5 ms|10 ms|20 ms|50 ms|100 ms|125 ms (default)|", "allowance list: " + labels(al));
    auto alFive = common_values(CommonBox::OutputPacedAllowanceUs, 0, 1000000, 125000, 5000);
    check(labels(alFive) == "0 (None)|5 ms|10 ms|20 ms|50 ms|100 ms|125 ms (default)|", "allowance list with 5 ms in use: " + labels(alFive));
    for (int b = static_cast<int>(CommonBox::TempoPercent); b <= static_cast<int>(CommonBox::ProcessingMicroseconds); ++b)
        check(ascending(common_values(static_cast<CommonBox>(b), 0, 2000000000, -1, -1)), "main-window list " + std::to_string(b) + " ascending");

    // ---- the same base values as the Android player's
    if (argc > 1) {
        std::ifstream in(argv[1]);
        std::stringstream all;
        all << in.rdbuf();
        const std::string java = all.str();
        check(!java.empty(), "the Android CommonValues.java was read");
        check(java_array(java, "VOICES") == common_base_values(CommonBox::VoiceLimit), "Android voices list matches");
        check(java_array(java, "REVERB") == common_base_values(CommonBox::ReverbAmount), "Android reverb list matches");
        check(java_array(java, "QUEUE") == common_base_values(CommonBox::SynthQueueSize), "Android queue list matches");
        check(java_array(java, "EVENT_BUFFER") == common_base_values(CommonBox::EventBufferSize), "Android event buffer list matches");
        check(java_array(java, "STEP_US") == common_base_values(CommonBox::EventBufferStepUs), "Android step list matches");
        check(java_array(java, "TEMPO") == common_base_values(CommonBox::TempoPercent), "Android tempo list matches");
        check(java_array(java, "QUEUE_LENGTH") == common_base_values(CommonBox::QueueLength), "Android queue length list matches");
        check(java_array(java, "QUEUE_WAIT_US") == common_base_values(CommonBox::QueueWaitUs), "Android queue waiting-time list matches");
        check(java_array(java, "QUEUE_POLYPHONY") == common_base_values(CommonBox::QueuePolyphony), "Android polyphony list matches");
        check(java_array(java, "BITRATE") == common_base_values(CommonBox::ProcessingBitrate), "Android bitrate list matches");
        check(java_array(java, "EVENTS_PER_SECOND") == common_base_values(CommonBox::ProcessingEventsPerSecond), "Android events-per-second list matches");
        check(java_array(java, "PROCESSING_US") == common_base_values(CommonBox::ProcessingMicroseconds), "Android processing time list matches");
    }

    std::printf("common-values tests: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

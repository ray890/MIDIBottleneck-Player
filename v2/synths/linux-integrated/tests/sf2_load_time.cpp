// midibn-sf2-loadtime, Linux (twin of synths/win-integrated/tests/sf2_load_time.cpp; "loading it takes a long
// time ... causes the MIDIBottleneck Player UI to hang"): measurement only. Loads one SF2 soundfont the way the Linux player's Sonivox
// output does (SonivoxLinuxOutput::load_bank_file: a reader by position over the file, DlsBank::load_sf2) and prints how long it took,
// split into the SF2 -> DLS conversion and Sonivox's DLS parse, with the number of reads each made. The file is only read (O_RDONLY).
//   Usage: midibn-sf2-loadtime <file.sf2> [repeats] [--buffered]
//   default     one pread() per read (the reader the player used before an earlier change)
//   --whole-only  only the whole load (DlsBank::load_sf2), not the split into conversion and parse
//   --buffered  the player's reader now (BufferedFdReader, 1 MB window); first a check that it hands back the same bytes of the
//               converted bank as the plain reader (FNV-1a of the whole image both ways)
// Last line: "RESULT OK ..." (loaded), "RESULT FAIL <reason>" (the file opened but did not load), "RESULT ERROR <reason>" (could not run).
#include "dls_bank.h"
#include "sf2_to_dls.h"
#include "buffered_fd_reader.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace midibn;

namespace {

double now_ms()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Counter { unsigned long long calls = 0, bytes = 0; };

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("RESULT ERROR usage: midibn-sf2-loadtime <file.sf2> [repeats] [--buffered]\n"); return 2; }
    bool use_buffered = false, whole_only = false;
    int repeats = 1;
    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) == "--buffered") use_buffered = true;
        else if (std::string(argv[i]) == "--whole-only") whole_only = true;
        else if (std::atoi(argv[i]) >= 1) repeats = std::atoi(argv[i]);
        else { std::printf("RESULT ERROR unknown option: %s\n", argv[i]); return 2; }   // a misspelt --buffered measured the other reader
    }
    const int fd = ::open(argv[1], O_RDONLY);
    if (fd < 0) { std::printf("RESULT ERROR cannot open %s (%s)\n", argv[1], std::strerror(errno)); return 2; }
    struct stat st;
    if (::fstat(fd, &st) != 0 || st.st_size <= 0) { ::close(fd); std::printf("RESULT ERROR empty or unreadable\n"); return 2; }
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    Counter c;
    const sf2::ReadAtFn plain_at = [fd, &c](uint64_t offset, void* buffer, size_t count) -> bool {   // as the player's reader before
        ++c.calls; c.bytes += count;
        return synths::BufferedFdReader::read_direct(fd, offset, buffer, count);
    };
    synths::BufferedFdReader buffered(fd, size);
    const sf2::ReadAtFn buffered_at = [&buffered, &c](uint64_t offset, void* buffer, size_t count) -> bool {
        ++c.calls; c.bytes += count;
        return buffered.read(offset, buffer, count);
    };
    if (use_buffered) {
        sf2::DlsImage img;
        std::string error;
        if (!sf2::convert_file_to_image(plain_at, size, img, error, nullptr, sf2::available_sound_budget())) {
            std::printf("RESULT FAIL conversion: %s\n", error.c_str()); ::close(fd); return 1;
        }
        unsigned long long sums[2] = {};
        for (int way = 0; way < 2; ++way) {
            unsigned long long h = 1469598103934665603ull;
            std::vector<uint8_t> chunk(4099);   // an odd size, so the reads cross the 1 MB window's edges (Windows used 29 bytes; on a
                                                // network or 9p drive the plain way's millions of tiny reads took more than 10 minutes)
            for (uint64_t at = 0; at < img.size; at += chunk.size()) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(chunk.size(), img.size - at));
                if (!img.read(way ? buffered_at : plain_at, at, chunk.data(), n)) { std::printf("RESULT ERROR image read failed\n"); ::close(fd); return 2; }
                for (size_t i = 0; i < n; ++i) { h ^= chunk[i]; h *= 1099511628211ull; }
            }
            sums[way] = h;
        }
        std::printf("bank bytes: plain %016llx, buffered %016llx: %s\n", sums[0], sums[1], sums[0] == sums[1] ? "SAME" : "DIFFERENT");
        if (sums[0] != sums[1]) { std::printf("RESULT FAIL the buffered reader changed the bank's bytes\n"); ::close(fd); return 1; }
    }
    const sf2::ReadAtFn chosen = use_buffered ? buffered_at : plain_at;
    int rc = 0;
    for (int run = 1; run <= repeats && rc == 0; ++run) {
        std::string error;
        if (whole_only) {   // one DlsBank::load_sf2 only (the load the player makes): no split into conversion and parse
            android::DlsBank only;
            c = Counter();
            const double w0 = now_ms();
            const bool only_ok = only.load_sf2(chosen, size, std::string("probe"), error, 0);
            const double only_ms = now_ms() - w0;
            if (!only_ok) { std::printf("RESULT FAIL load_sf2: %s\n", error.c_str()); rc = 1; break; }
            std::printf("run %d: whole load_sf2 %.0f ms (%llu reads, %.1f MB asked for)\n", run, only_ms, c.calls, c.bytes / 1048576.0);
            if (run == repeats) std::printf("RESULT OK whole_ms=%.0f reads=%llu\n", only_ms, c.calls);
            continue;
        }
        sf2::DlsImage img;
        sf2::ConvertStats cs;
        c = Counter();
        double t0 = now_ms();
        const bool converted = sf2::convert_file_to_image(chosen, size, img, error, &cs, sf2::available_sound_budget());
        const double convert_ms = now_ms() - t0;
        const Counter conv = c;
        if (!converted) { std::printf("RESULT FAIL conversion: %s\n", error.c_str()); rc = 1; break; }
        android::DlsBank parsed;
        c = Counter();
        t0 = now_ms();
        const bool parsed_ok = parsed.load_image(img, chosen, "probe", error);
        const double parse_ms = now_ms() - t0;
        const Counter par = c;
        if (!parsed_ok) { std::printf("RESULT FAIL parse: %s\n", error.c_str()); rc = 1; break; }
        android::DlsBank full;
        c = Counter();
        t0 = now_ms();
        const bool whole_ok = full.load_sf2(chosen, size, std::string("probe"), error, 0);
        const double whole_ms = now_ms() - t0;
        if (!whole_ok) { std::printf("RESULT FAIL load_sf2: %s\n", error.c_str()); rc = 1; break; }
        std::printf("run %d: image %.1f MB; convert %.0f ms (%llu reads, %.1f MB); parse %.0f ms (%llu reads, %.1f MB); whole load_sf2 %.0f ms (%llu reads)\n",
                    run, img.size / 1048576.0, convert_ms, conv.calls, conv.bytes / 1048576.0, parse_ms, par.calls, par.bytes / 1048576.0,
                    whole_ms, c.calls);
        if (run == repeats) std::printf("RESULT OK convert_ms=%.0f parse_ms=%.0f whole_ms=%.0f parse_reads=%llu\n", convert_ms, parse_ms, whole_ms, par.calls);
    }
    ::close(fd);
    return rc;
}

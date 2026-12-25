// midibn-sf2-loadtime ("loading it takes a long time ... causes the MIDIBottleneck Player UI to hang"): measurement
// only. Loads one SF2 soundfont the way the Windows player's Sonivox output does (SonivoxWinOutput::load_bank_file: a ReadFile reader by
// position, DlsBank::load_sf2) and prints how long it took, split into the SF2 -> DLS conversion and Sonivox's DLS parse, with the
// number of reads each made. The file is only read (opened with GENERIC_READ). Usage: midibn-sf2-loadtime <file.sf2> [repeats]
// Last line: "RESULT OK ..." (loaded), "RESULT FAIL <reason>" (the file opened but did not load), "RESULT ERROR <reason>" (could not run).
#include "dls_bank.h"
#include "sf2_to_dls.h"
#include "sv_lib_table.h"
#include "buffered_file_reader.h"
#include <vector>

#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace midibn;

namespace {

double now_ms()
{
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return 1000.0 * static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}

struct Counter { unsigned long long calls = 0, bytes = 0; };

// what a load cost whatever else the PC does: this program's own file reads (Windows' count) and its processor time.
struct Cost {
    unsigned long long reads = 0, bytes = 0; double cpu_ms = 0;
    static Cost now()
    {
        Cost k; IO_COUNTERS io = {}; FILETIME a, b, kt, ut;
        if (GetProcessIoCounters(GetCurrentProcess(), &io)) { k.reads = io.ReadOperationCount; k.bytes = io.ReadTransferCount; }
        if (GetProcessTimes(GetCurrentProcess(), &a, &b, &kt, &ut))
            k.cpu_ms = ((static_cast<double>(kt.dwHighDateTime) + ut.dwHighDateTime) * 4294967296.0 + kt.dwLowDateTime + ut.dwLowDateTime) / 1e4;
        return k;
    }
};

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) { std::printf("RESULT ERROR usage: midibn-sf2-loadtime <file.sf2> [repeats]\n"); return 2; }
    int repeats = 1;
    bool use_buffered = false, check = true;
    for (int i = 2; i < argc; ++i) {   // "--buffered" without a number before it, or misspelt, measured the other reader
        if (std::string(argv[i]) == "--buffered") use_buffered = true;
        else if (std::string(argv[i]) == "--no-check") check = false;   // with --buffered: times only, without the slow comparison
        else if (std::atoi(argv[i]) >= 1) repeats = std::atoi(argv[i]);
        else { std::printf("RESULT ERROR unknown option: %s\n", argv[i]); return 2; }
    }
    HANDLE f = CreateFileA(argv[1], GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { std::printf("RESULT ERROR cannot open (Windows error %lu)\n", GetLastError()); return 2; }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0) { CloseHandle(f); std::printf("RESULT ERROR empty or unreadable\n"); return 2; }
    Counter c;
    const sf2::ReadAtFn read_at = [f, &c](uint64_t offset, void* buffer, size_t count) -> bool {   // as load_bank_file's reader
        ++c.calls; c.bytes += count;
        LONG high = static_cast<LONG>(offset >> 32);
        SetLastError(NO_ERROR);
        if (SetFilePointer(f, static_cast<LONG>(offset & 0xFFFFFFFFu), &high, FILE_BEGIN) == INVALID_SET_FILE_POINTER && GetLastError() != NO_ERROR)
            return false;
        uint8_t* out = static_cast<uint8_t*>(buffer);
        while (count) {
            DWORD got = 0;
            if (!ReadFile(f, out, static_cast<DWORD>(std::min<size_t>(count, 1u << 24)), &got, nullptr) || got == 0) return false;
            out += got; count -= got;
        }
        return true;
    };
    // --buffered (third argument): the player's reader since an earlier change (BufferedFileReader); first a check that it hands back the same
    // bytes of the converted bank as the plain reader (FNV-1a of the whole image both ways).
    synths::BufferedFileReader buffered(f, static_cast<uint64_t>(size.QuadPart));
    const sf2::ReadAtFn plain_at = read_at;
    const sf2::ReadAtFn buffered_at = [&buffered, &c](uint64_t offset, void* buffer, size_t count) -> bool {
        ++c.calls; c.bytes += count;
        return buffered.read(offset, buffer, count);
    };
    if (use_buffered && check) {
        sf2::DlsImage img;
        std::string error;
        if (!sf2::convert_file_to_image(plain_at, static_cast<uint64_t>(size.QuadPart), img, error, nullptr, sf2::available_sound_budget())) {
            std::printf("RESULT FAIL conversion: %s\n", error.c_str()); CloseHandle(f); return 1;
        }
        // and a third way, sf2::ImageReader over the player's reader, as DlsBank hands the bank to Sonivox.
        sf2::ImageReader reader(img, buffered_at);
        unsigned long long sums[3] = {};
        for (int way = 0; way < 3; ++way) {
            unsigned long long h = 1469598103934665603ull;
            std::vector<uint8_t> chunk(29);   // an odd size, so the reads cross the window's edges
            for (uint64_t at = 0; at < img.size; at += chunk.size()) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(chunk.size(), img.size - at));
                if (!(way == 2 ? reader.read(at, chunk.data(), n) : img.read(way ? buffered_at : plain_at, at, chunk.data(), n))) { std::printf("RESULT ERROR image read failed\n"); CloseHandle(f); return 2; }
                for (size_t i = 0; i < n; ++i) { h ^= chunk[i]; h *= 1099511628211ull; }
            }
            sums[way] = h;
        }
        const bool same = sums[0] == sums[1] && sums[0] == sums[2];
        std::printf("bank bytes: plain %016llx, buffered %016llx, as Sonivox gets them %016llx: %s\n", sums[0], sums[1], sums[2], same ? "SAME" : "DIFFERENT");
        if (!same) { std::printf("RESULT FAIL the buffered reader changed the bank's bytes\n"); CloseHandle(f); return 1; }
    }
    const sf2::ReadAtFn chosen = use_buffered ? buffered_at : plain_at;
    int rc = 0;
    for (int run = 1; run <= repeats && rc == 0; ++run) {
        // 1. the split: conversion, then Sonivox's parse of the image (DlsBank::load_image)
        std::string error;
        sf2::DlsImage img;
        sf2::ConvertStats st;
        c = Counter();
        double t0 = now_ms();
        const bool converted = sf2::convert_file_to_image(chosen, static_cast<uint64_t>(size.QuadPart), img, error, &st, sf2::available_sound_budget());
        const double convert_ms = now_ms() - t0;
        const Counter conv = c;
        if (!converted) { std::printf("RESULT FAIL conversion: %s\n", error.c_str()); rc = 1; break; }
        android::DlsBank parsed;
        c = Counter();
        t0 = now_ms();
        const bool parsed_ok = parsed.load_image(img, chosen,"probe", error);
        const double parse_ms = now_ms() - t0;
        const Counter par = c;
        if (!parsed_ok) { std::printf("RESULT FAIL parse: %s\n", error.c_str()); rc = 1; break; }
        // 2. the whole load as the player makes it (DlsBank::load_sf2)
        android::DlsBank full;
        c = Counter();
        const Cost k0 = Cost::now();
        t0 = now_ms();
        const uint64_t file_bytes = static_cast<uint64_t>(size.QuadPart);
        bool whole_ok = full.load_sf2(chosen,file_bytes, std::string("probe"), error, 0);
        const double whole_ms = now_ms() - t0;
        const Cost k1 = Cost::now();
        if (!whole_ok) { std::printf("RESULT FAIL load_sf2: %s\n", error.c_str()); rc = 1; break; }
        std::printf("run %d: image %.1f MB; convert %.0f ms (%llu reads, %.1f MB); parse %.0f ms (%llu reads, %.1f MB); whole load_sf2 %.0f ms (%llu reads)\n",
                    run, img.size / 1048576.0, convert_ms, conv.calls, conv.bytes / 1048576.0, parse_ms, par.calls, par.bytes / 1048576.0,
                    whole_ms, c.calls);
        std::printf("run %d: whole load_sf2: processor time %.0f ms; %llu file reads, %.1f MB read from the file; %u sounds, %u sample pieces, %.1f MB of headers\n",
                    run, k1.cpu_ms - k0.cpu_ms, k1.reads - k0.reads, (k1.bytes - k0.bytes) / 1048576.0, st.regions, st.waves, img.head.size() / 1048576.0);
        if (run == repeats) std::printf("RESULT OK convert_ms=%.0f parse_ms=%.0f whole_ms=%.0f parse_reads=%llu\n", convert_ms, parse_ms, whole_ms, par.calls);
    }
    CloseHandle(f);
    return rc;
}

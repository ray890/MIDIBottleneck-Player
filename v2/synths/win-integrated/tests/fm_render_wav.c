/* fm_render_wav.c - renders a short generated test song through the FM engine (fm.cmake) offline into a 16-bit stereo WAV file,
 * for listening. Nothing is played. Own code, GPL version 3. Generated notes only (never a user's file).
 * Usage: midibn-fm-render-wav <out.wav>   Exit 0 = written and neither part silent; 1 = a part is silent; 2 = error (a failed write too).
 * Part 1: the package's fixed test sequence (third_party/fm-engine/test/seq.h: the FM-1's factory DX7 voices, about 6 s).
 * Part 2: General MIDI (GM System On, then a few General MIDI programs and drums, about 9 s). */
#include <stdio.h>
#include <string.h>
#include "fmsynth.h"
#include "seq.h"

#ifndef FMX_RATE_HZ
#define FMX_RATE_HZ 44100u
#endif

static FILE *g_out;
static uint32_t g_frames;
static uint32_t g_peak;
static int g_refused;

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void write_header(uint32_t frames)
{
    uint8_t h[44];
    const uint32_t bytes = frames * 4u;
    memcpy(h, "RIFF", 4); put32(h + 4, 36u + bytes); memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16u); put16(h + 20, 1u); put16(h + 22, 2u); put32(h + 24, FMX_RATE_HZ); put32(h + 28, FMX_RATE_HZ * 4u);
    put16(h + 32, 4u); put16(h + 34, 16u); memcpy(h + 36, "data", 4); put32(h + 40, bytes);
    fseek(g_out, 0, SEEK_SET);
    fwrite(h, 1, 44, g_out);
}

static void render(uint32_t frames)
{
    static int16_t buf[128 * 2];
    while (frames) {
        uint32_t n = frames < 128u ? frames : 128u, i;
        fmsynth_render_s16(buf, n);
        for (i = 0; i < n * 2u; i++) { int v = buf[i] < 0 ? -buf[i] : buf[i]; if ((uint32_t)v > g_peak) g_peak = (uint32_t)v; }
        fwrite(buf, 4, n, g_out);
        g_frames += n; frames -= n;
    }
}

static void msg(const uint8_t *b, uint32_t n)
{
    if (fmsynth_midi(b, n) != 0) { fprintf(stderr, "message refused\n"); g_refused++; }
}
static void m3(uint8_t a, uint8_t b, uint8_t c) { uint8_t m[3]; m[0] = a; m[1] = b; m[2] = c; msg(m, (a & 0xF0u) == 0xC0u ? 2u : 3u); }

int main(int argc, char **argv)
{
    uint32_t e = 0, blk;
    static const uint8_t gm_on[6] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    static const uint8_t progs[4] = { 0, 24, 48, 61 };   /* piano, nylon guitar, strings, brass section */
    static const uint8_t chord[3] = { 60, 64, 67 };
    unsigned p, i, peak1;
    const uint32_t beat = FMX_RATE_HZ / 2u;              /* half a second */
    if (argc < 2) { fprintf(stderr, "usage: midibn-fm-render-wav <out.wav>\n"); return 2; }
    if (fmsynth_init(FMX_RATE_HZ) != 0) { fprintf(stderr, "engine refused %u Hz\n", (unsigned)FMX_RATE_HZ); return 2; }
    g_out = fopen(argv[1], "wb");
    if (!g_out) { fprintf(stderr, "cannot write %s\n", argv[1]); return 2; }
    write_header(0);

    /* part 1: the fixed sequence, block by block (its times are 128-frame blocks at 44,100 Hz; at 22,050 Hz it plays slower) */
    for (blk = 0; blk < SEQ_BLOCKS; blk++) {
        for (; e < SEQ_N && g_seq[e].blk <= blk; e++)
            if (!g_seq[e].unsettled) msg(g_seq[e].b, g_seq[e].n);
        render(128u);
    }
    fmsynth_panic();
    render(beat);
    peak1 = g_peak; g_peak = 0;

    /* part 2: General MIDI */
    msg(gm_on, sizeof gm_on);
    render(beat / 2u);
    for (p = 0; p < 4u; p++) {
        m3(0xC0, progs[p], 0);
        for (i = 0; i < 3u; i++) m3(0x90, chord[i], 96);
        m3(0x99, 36, 110); m3(0x99, 42, 90);             /* bass drum, closed hi-hat */
        render(beat);
        m3(0x99, 38, 100); m3(0x99, 42, 90);             /* snare, hi-hat */
        render(beat);
        for (i = 0; i < 3u; i++) m3(0x80, chord[i], 0);
        render(beat / 2u);
    }
    m3(0xC0, 73, 0);                                     /* flute: a short scale */
    for (i = 0; i < 8u; i++) {
        static const uint8_t sc[8] = { 72, 74, 76, 77, 79, 81, 83, 84 };
        m3(0x90, sc[i], 100); render(beat / 2u); m3(0x80, sc[i], 0);
    }
    render(beat * 2u);

    write_header(g_frames);
    { const int bad = ferror(g_out); if (fclose(g_out) != 0 || bad) { fprintf(stderr, "ERROR: %s could not be written completely\n", argv[1]); return 2; } }   /* a full disk said "wrote" */
    if (g_refused) { fprintf(stderr, "ERROR: the engine refused %d message(s)\n", g_refused); return 2; }
    printf("wrote %s: %u frames at %u Hz (%.1f s), peak %u (DX7 part) and %u (General MIDI part) of 32767\n", argv[1], (unsigned)g_frames, (unsigned)FMX_RATE_HZ,
           (double)g_frames / FMX_RATE_HZ, peak1, (unsigned)g_peak);
    return g_peak && peak1 ? 0 : 1;
}

/* Sonivox's sound engine itself (lib_src): the noise sounds are the same on 32-bit and 64-bit builds, the low-pass filter stays quiet at
 * half the output rate, layers of one note in a key group play together, a note ends at its note-off after a release sound, and
 * ordinary songs sound exactly as before. Built and run by engine_sound_run.js (which also plants faults).
 * Exit code: 0 all right, 1 a check failed, 2 the test could not run. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "eas.h"
#include "eas_data.h"
#include "eas_reverb.h"
#include "eas_synth.h"
#include "eas_wtengine.h"
#include "eas_mdls.h"
#include "eas_vm_protos.h"

void MIDIBN_SetStealRule (EAS_DATA_HANDLE pEASData, EAS_I32 rule);

static int failed = 0, done = 0;
static void check (int ok, const char *what)
{
    ++done;
    if (!ok) { ++failed; printf("FAIL %s\n", what); }
}
static void cannot (const char *what) { printf("RESULT ERROR %s\n", what); exit(2); }

typedef struct { EAS_DATA_HANDLE eas; EAS_HANDLE midi; unsigned long hash; double sum; long count; } PLAY;

static void start (PLAY *p, int rule)
{
    memset(p, 0, sizeof *p);
    p->hash = 2166136261ul;
    if (EAS_Init(&p->eas) != EAS_SUCCESS) cannot("EAS_Init");
    if (EAS_OpenMIDIStream(p->eas, &p->midi, NULL) != EAS_SUCCESS) cannot("EAS_OpenMIDIStream");
    MIDIBN_SetStealRule(p->eas, rule);
}
static void send (PLAY *p, int a, int b, int c)
{
    EAS_U8 m[3];
    m[0] = (EAS_U8) a; m[1] = (EAS_U8) b; m[2] = (EAS_U8) c;
    if (EAS_WriteMIDIStream(p->eas, p->midi, m, (a & 0xe0) == 0xc0 ? 2 : 3) != EAS_SUCCESS) cannot("EAS_WriteMIDIStream");
}
static void render (PLAY *p, int blocks)
{
    EAS_PCM out[2 * 128];
    EAS_I32 got;
    int k;
    while (blocks--)
    {
        got = 0;
        if (EAS_Render(p->eas, out, 128, &got) != EAS_SUCCESS || got != 128) cannot("EAS_Render");
        for (k = 0; k < 256; k++)
        {
            p->hash = ((p->hash ^ (unsigned short) out[k]) * 16777619ul) & 0xfffffffful;
            p->sum += (double) out[k] * out[k];
            p->count++;
        }
    }
}
static double level (const PLAY *p) { return p->sum <= 0 ? -120 : 10 * log10(p->sum / p->count / (32768.0 * 32768.0)); }
/* the reverb's settings in the order and with the calls of SonivoxSynth::apply_settings */
extern void MIDIBN_SetLimiter (EAS_DATA_HANDLE pEASData, EAS_I32 on);
static void set_reverb (PLAY *p, int room, int on, int percent)
{
    if (EAS_SetParameter(p->eas, EAS_MODULE_REVERB, EAS_PARAM_REVERB_PRESET, room) != EAS_SUCCESS
        || EAS_SetParameter(p->eas, EAS_MODULE_REVERB, EAS_PARAM_REVERB_BYPASS, !on) != EAS_SUCCESS
        || EAS_SetParameter(p->eas, EAS_MODULE_REVERB, EAS_PARAM_REVERB_WET, percent * 32767 / 100) != EAS_SUCCESS) cannot("EAS_SetParameter");
}
static double next_level (PLAY *p, int blocks) { p->sum = 0; p->count = 0; render(p, blocks); return level(p); }
static void stop (PLAY *p) { EAS_CloseMIDIStream(p->eas, p->midi); EAS_Shutdown(p->eas); }

/* General MIDI Seashore, Helicopter and Gunshot: Sonivox makes them with its noise generator, a 32-bit sequence */
static void noise_sounds (void)
{
    static const struct { int program; const char *name; unsigned long want; } sounds[3] = {
        { 122, "Seashore", WANT_SEASHORE }, { 125, "Helicopter", WANT_HELICOPTER }, { 127, "Gunshot", WANT_GUNSHOT } };
    int i;
    char what[120];
    for (i = 0; i < 3; i++)
    {
        PLAY p;
        start(&p, 0);
        send(&p, 0xc0, sounds[i].program, 0);
        send(&p, 0x90, 60, 100);
        render(&p, 300);
        send(&p, 0x80, 60, 0);
        render(&p, 100);
        printf("noise %-10s hash %08lx level %.1f dB\n", sounds[i].name, p.hash, level(&p));
        sprintf(what, "%s is the same as on a 32-bit build (%08lx, not %08lx)", sounds[i].name, sounds[i].want, p.hash);
        check(p.hash == sounds[i].want, what);
        stop(&p);
    }
}

/* 16 channels, every other General MIDI sound and the drums, more notes than voices, pedal, bends and the modulation wheel */
static void ordinary_song (int rule, int reverb, unsigned long want)
{
    PLAY p;
    unsigned long r = 12345;
    int i;
    char what[120];
    start(&p, rule);
    if (reverb) { set_reverb(&p, 1, 1, 85); render(&p, 1); set_reverb(&p, 1, 1, 85); }   /* twice, as the synth does */
#define RND(n) ((int) (((r = r * 1103515245ul + 12345ul) & 0xfffffffful) >> 16) % (n))
    for (i = 0; i < 6000; i++)
    {
        int ch = RND(16), kind = RND(40), a = RND(128), b = RND(128);
        if (kind == 0) { if (a != 122 && a != 125 && a != 127) send(&p, 0xc0 | ch, a, 0); }
        else if (kind == 1) send(&p, 0xb0 | ch, 64, b);
        else if (kind == 2) send(&p, 0xe0 | ch, a, b);
        else if (kind == 3) send(&p, 0xb0 | ch, 1, b);
        else if (kind < 24) send(&p, 0x90 | ch, 24 + a % 80, 1 + b % 127);
        else send(&p, 0x80 | ch, 24 + a % 80, 0);
        if (i % 3 == 0) render(&p, 1);
    }
    render(&p, 400);
    printf("song  rule %d %s hash %08lx level %.1f dB\n", rule, reverb ? "wet" : "   ", p.hash, level(&p));
    sprintf(what, "an ordinary song sounds as before, rule %d, reverb %d (%08lx, not %08lx)", rule, reverb, want, p.hash);
    check(p.hash == want, what);
    stop(&p);
}

/* one voice through the engine: a looped 441 Hz tone for one second, then its silence for one, with a fixed cutoff and resonance */
static void one_filter (const S_EAS_RATE *rate, double cutoffHz, int resonance, double *tone, double *after, unsigned long *hash)
{
    static EAS_SAMPLE wave[600], quiet[600];
    static EAS_PCM audio[256];
    static EAS_I32 mix[512];
    S_WT_VOICE v;
    S_WT_INT_FRAME f;
    int half, b, k, blocks = (int) (rate->sampleRate / 128);
    int len = 500;
    for (k = 0; k < 600; k++)   /* the sound begins at the second sample: the one before it holds the loop's last, as eas_mdls.c lays it out */
        wave[k] = (EAS_SAMPLE) (16000 * sin(2 * 3.14159265358979 * ((k + len - 1) % len) * 10 / len));
    memset(&v, 0, sizeof v);
    memset(&f, 0, sizeof f);
    MIDIBN_SV_CLEAR_FLOAT_FILTER(v.filter);
    v.gainLeft = v.gainRight = 23170;
    f.pRate = rate; f.pAudioBuffer = audio; f.pMixBuffer = mix; f.numSamples = 128;
    f.frame.phaseIncrement = 32768; f.frame.gainTarget = f.prevGain = 16384;
    *hash = 2166136261ul;
    for (half = 0; half < 2; half++)
    {
        EAS_SAMPLE *w = (half ? quiet : wave) + 1;
        double most = 0;
        v.phaseAccum = v.loopStart = (EAS_U32) w; v.loopEnd = (EAS_U32) (w + len - 1); v.phaseFrac = 0;
        for (b = 0; b < blocks; b++)
        {
            memset(mix, 0, sizeof mix);
            WT_SetFilterCoeffsFloat(&v.filter, &f, (EAS_I32) floor(6900 + 1200 * log(cutoffHz / 440) / log(2.0) + 0.5), resonance);
            WT_ProcessVoice(&v, &f);
            for (k = 0; k < 128; k++)
            {
                *hash = ((*hash ^ (unsigned short) audio[k]) * 16777619ul) & 0xfffffffful;
                if (b >= blocks / 8 && fabs((double) audio[k]) > most) most = fabs((double) audio[k]);
            }
        }
        *(half ? after : tone) = most;
    }
}
static void filter_at_half_rate (void)
{
    static const int resonances[4] = { 1, 4, 16, 31 };
    static const double parts[5] = { 0.4955, 0.499, 0.5, 0.6, 0.9 };   /* of the output rate */
    PLAY p;
    int r, i;
    unsigned long h, all = 2166136261ul;
    char what[200];
    double tone, after;
    start(&p, 0);
    for (r = 0; r < 4; r++)
        for (i = 0; i < 5; i++)
        {
            double expect = 3992 /* the highest of the 50 samples of a wave of 4000 */ * pow(10, -resonances[r] * 0.75 / 40), fs = (double) p.eas->pRate->sampleRate;
            one_filter(p.eas->pRate, parts[i] * fs, resonances[r], &tone, &after, &h);
            sprintf(what, "cutoff %.0f Hz of %.0f, resonance %d: tone %.0f (expected %.0f), after it %.0f (expected 0)", parts[i] * fs, fs, resonances[r], tone, expect, after);
            check(fabs(tone - expect) < 3 && after < 3, what);
        }
    /* everywhere else the filter's output is as before, to the bit */
    for (r = 0; r < 4; r++)
        for (i = 1; i < 25; i++)
        {
            one_filter(p.eas->pRate, i * 440.0, resonances[r], &tone, &after, &h);
            all = ((all ^ h) * 16777619ul) & 0xfffffffful;
        }
    printf("filter below     hash %08lx\n", all);
    sprintf(what, "the filter below half the rate is as before (%08lx, not %08lx)", (unsigned long) WANT_FILTER, all);
    check(all == WANT_FILTER, what);
    stop(&p);
}

/* A small bank made here: program 0 = one sound of two layers (as a stereo hi-hat has) in one key group; program 1 = a held sound with a
 * release sound (trigger=release in an SFZ file). Every sample has the same value; only which voices play is looked at. */
static S_DLS bank;
static void make_bank (void)
{
    static S_PROGRAM programs[2];
    static S_DLS_REGION regions[4];
    static S_DLS_ARTICULATION arts[2];
    static EAS_U32 len[1], offset[1];
    static EAS_SAMPLE samples[400000];
    int i;
    for (i = 0; i < (int) (sizeof samples / sizeof samples[0]); i++) samples[i] = 1000;
    len[0] = (EAS_U32) sizeof samples; offset[0] = 0;
    for (i = 0; i < 2; i++)
    {
        arts[i].eg1.attackTime = arts[i].eg1.holdTime = arts[i].eg1.decayTime = ZERO_TIME_IN_CENTS;
        arts[i].eg2 = arts[i].eg1;
        arts[i].eg1.sustainLevel = 32767; arts[i].eg1.releaseTime = 20; arts[i].eg1ShutdownTime = 8000;   /* steps of 32767 per 128 frames: about 9 s and 23 ms */
        arts[i].pan = (EAS_I8) (i ? 63 : -63);
        programs[i].locale = ((EAS_U32) DEFAULT_MELODY_BANK_NUMBER << 8) | (EAS_U32) i;
        programs[i].regionIndex = FLAG_RGN_IDX_DLS_SYNTH | (EAS_U32) (2 * i);
    }
    for (i = 0; i < 4; i++)
    {
        S_REGION *r = &regions[i].wtRegion.region;
        r->rangeHigh = 127; regions[i].velHigh = 127; regions[i].midibnRandHigh = 0xffff;
        r->keyGroupAndFlags = REGION_FLAG_NON_SELF_EXCLUSIVE | (i == 3 ? 0 : REGION_FLAG_IS_LOOPED) | (i < 2 ? 0x100 : 0) | (i & 1 ? REGION_FLAG_LAST_REGION : 0);
        regions[i].wtRegion.gain = 32767; regions[i].wtRegion.loopEnd = 1000; regions[i].wtRegion.artIndex = (EAS_U16) (i & 1);
    }
    regions[3].midibnFlags = MIDIBN_RGN_RELEASE | MIDIBN_RGN_RELEASE_KEY;
    memset(&bank, 0, sizeof bank);
    bank.pDLSPrograms = programs; bank.pDLSRegions = regions; bank.pDLSArticulations = arts; bank.pDLSSampleLen = len; bank.pDLSSampleOffsets = offset;
    bank.pDLSSamples = samples; bank.numDLSPrograms = 2; bank.numDLSRegions = 4; bank.numDLSArticulations = 2; bank.numDLSSamples = 1;
    bank.refCount = 100; bank.midibnHasRelease = 1;
}
static void start_with_bank (PLAY *p, int rule, int voices)
{
    start(p, rule);
    if (EAS_CloseMIDIStream(p->eas, p->midi) != EAS_SUCCESS) cannot("EAS_CloseMIDIStream");
    p->eas->pVoiceMgr->pGlobalDLS = &bank;
    if (EAS_OpenMIDIStream(p->eas, &p->midi, NULL) != EAS_SUCCESS) cannot("EAS_OpenMIDIStream with the bank");
    if (p->eas->pVoiceMgr->pSynth[0] == NULL || p->eas->pVoiceMgr->pSynth[0]->pDLS != &bank) cannot("the bank is not in use");
    if (voices && VMSetPolyphony(p->eas->pVoiceMgr, p->eas->pVoiceMgr->pSynth[0], voices) != EAS_SUCCESS) cannot("VMSetPolyphony");
}
static void stop_with_bank (PLAY *p) { p->eas->pVoiceMgr->pGlobalDLS = NULL; p->eas->pVoiceMgr->pSynth[0]->pDLS = NULL; stop(p); }
/* voices held (neither let go nor fading out) that play this region (0 to 3) and this key (-1 = any) */
static int held (const PLAY *p, int region, int key)
{
    const S_VOICE_MGR *m = p->eas->pVoiceMgr;
    int i, n = 0;
    for (i = 0; i < m->voiceEnd; i++)
        if (m->voices[i].voiceState == eVoiceStatePlay && (int) (m->voices[i].regionIndex & REGION_INDEX_MASK) == region && (key < 0 || m->voices[i].note == key)) n++;
    return n;
}

/* a key group ends the notes before, never the other layers of the same note */
static void layers_in_a_key_group (void)
{
    static const int rules[3] = { 0, 2, 3 };
    char what[160];
    int i, limit;
    PLAY p;
    for (i = 0; i < 3; i++)
        for (limit = 0; limit <= 2; limit += 2)   /* 2 = every voice is busy, the layers wait in voices taken over */
        {
            start_with_bank(&p, rules[i], limit);
            send(&p, 0x90, 60, 100); render(&p, 8);
            sprintf(what, "both layers of a note in a key group play (rule %d, limit %d)", rules[i], limit);
            check(held(&p, 0, 60) == 1 && held(&p, 1, 60) == 1, what);
            send(&p, 0x90, 62, 100); render(&p, 8);
            sprintf(what, "the next note of the group ends both and plays both of its own (rule %d, limit %d)", rules[i], limit);
            check(held(&p, 0, 60) + held(&p, 1, 60) == 0 && held(&p, 0, 62) == 1 && held(&p, 1, 62) == 1, what);
            if (limit == 0)
            {
                send(&p, 0x90, 64, 100); send(&p, 0x90, 65, 100); render(&p, 8);
                sprintf(what, "of two notes of the group at the same moment the second plays, whole (rule %d)", rules[i]);
                check(held(&p, 0, -1) == 1 && held(&p, 1, -1) == 1 && held(&p, 0, 65) == 1 && held(&p, 1, 65) == 1, what);
            }
            stop_with_bank(&p);
        }
    start_with_bank(&p, 1, 0);
    send(&p, 0x90, 60, 100); render(&p, 8);
    check(held(&p, 0, 60) == 0 && held(&p, 1, 60) == 1, "\"Sonivox original\" keeps its own way: only the last layer goes on");
    stop_with_bank(&p);
}

/* a note that takes over the voice of a release sound (SFZ trigger=release) ends at its own note-off */
static void note_after_a_release_sound (void)
{
    char what[120];
    int rule;
    PLAY p;
    for (rule = 0; rule < 4; rule++)
    {
        start_with_bank(&p, rule, 2);
        send(&p, 0xc0, 1, 0);
        send(&p, 0x90, 60, 100); render(&p, 8);
        check(held(&p, 2, 60) == 1, "the held sound plays");
        send(&p, 0x80, 60, 0); render(&p, 8);
        check(held(&p, 3, 60) == 1, "the release sound plays");
        send(&p, 0x90, 64, 127); render(&p, 8);
        send(&p, 0x90, 65, 127); render(&p, 8);
        send(&p, 0xc0, 0, 0);   /* no release sounds now: they would take over the voices looked at */
        send(&p, 0x80, 64, 0); send(&p, 0x80, 65, 0); render(&p, 60);
        sprintf(what, "no note goes on after its note-off (rule %d: %d do)", rule, held(&p, 2, -1));
        check(held(&p, 2, -1) == 0, what);
        stop_with_bank(&p);
    }
}

/* the reverb keeps no old music while it is off, and a new room does not bring its own level for a block.
 * limiter: the two ways the engine mixes the reverb; how: 0 switched off and on, 1 its amount set to 0 and back */
static void play_chord (PLAY *p, int limiter, int percent)
{
    int k;
    start(p, 0);
    MIDIBN_SetLimiter(p->eas, limiter);
    set_reverb(p, 1, 1, percent);
    render(p, 1);
    set_reverb(p, 1, 1, percent);
    send(p, 0xc0, 19, 0);
    for (k = 0; k < 4; k++) send(p, 0x90, 48 + 7 * k, 120);
    render(p, 200);
}
static void sound_off (PLAY *p) { send(p, 0xb0, 120, 0); }
static void reverb_begins_empty (void)
{
    int limiter, how;
    for (limiter = 0; limiter < 2; limiter++)
        for (how = 0; how < 2; how++)
        {
            PLAY p;
            double loud, off, on, again;
            char what[160];
            play_chord(&p, limiter, 85);
            loud = next_level(&p, 20);
            set_reverb(&p, 1, how, how ? 0 : 85);
            sound_off(&p);
            render(&p, 1000);
            off = next_level(&p, 100);
            set_reverb(&p, 1, 1, 85);
            on = next_level(&p, 100);
            send(&p, 0x90, 60, 120);
            render(&p, 100);
            sound_off(&p);
            render(&p, 6);
            again = next_level(&p, 20);
            printf("reverb %s, limiter %d: playing %.1f dB, off %.1f, on again in silence %.1f, tail of a new note %.1f\n",
                   how ? "amount 0" : "off", limiter, loud, off, on, again);
            sprintf(what, "reverb switched on in silence is silent (limiter %d, way %d): %.1f dB", limiter, how, on);
            check(loud > -40 && off < -80 && on < -80, what);
            check(again > -60, "the reverb works after it was switched on again");
            stop(&p);
        }
}
static void new_room_keeps_the_level (void)
{
    int limiter, room;
    for (limiter = 0; limiter < 2; limiter++)
        for (room = 0; room < 4; room++)
        {
            PLAY p;
            double before, after;
            char what[160];
            if (room == 1) continue;
            play_chord(&p, limiter, 10);
            sound_off(&p);
            render(&p, 6);
            before = next_level(&p, 1);
            set_reverb(&p, room, 1, 10);
            after = next_level(&p, 1);
            printf("reverb room 1 to %d, limiter %d: tail %.1f dB, next block %.1f dB\n", room, limiter, before, after);
            sprintf(what, "a new room keeps the reverb's amount (room %d, limiter %d): %.1f then %.1f dB", room, limiter, before, after);
            check(before > -80 && after < before + 9, what);
            stop(&p);
        }
}

int main (void)
{
    reverb_begins_empty();
    new_room_keeps_the_level();
    make_bank();
    layers_in_a_key_group();
    note_after_a_release_sound();
    noise_sounds();
    ordinary_song(0, 0, WANT_SONG0);
    ordinary_song(0, 1, WANT_SONGWET);
    ordinary_song(1, 0, WANT_SONG1);
    filter_at_half_rate();
    printf("RESULT %s %d checks, %d failed (%d-bit)\n", failed ? "FAIL" : "OK", done, failed, (int) (sizeof(void *) * 8));
    return failed ? 1 : 0;
}

/* probe.c - plays the 3DO's own DSP building blocks at known settings so a
 * recording of the console (the reference emulator) shows how each setting
 * sounds. Black-box measurement: the program only uses the audio folio, as a
 * game does, and tools/reference/dspprobe/analyze.py reads the recording.
 *
 * Layout of the recording (44.1 kHz frames, after a 1 s lead-in of silence
 * and a 0.25 s marker of full-level noise on both channels):
 *   pass A  noise -> svfilter, left = LowPass,  right = BandPass
 *   pass B  noise -> svfilter, left = HighPass, right = Output
 *     each: for every Resonance in RES[], every Frequency in FREQ[]:
 *           STEP frames (the first SETTLE of them are skipped by the analysis)
 *   pass C  sawtooth alone: SAWF[] at full amplitude, then two amplitudes
 *   pass D  noise alone: NOISEA[]
 *   pass E  noise -> svfilter at Frequency 4000, left = LowPass, right =
 *           Output: for Resonance 0 and 0x7FFF, svfilter Amplitude 0x7FFF and
 *           0x2000, noise Amplitude 0x7FFF, 0x800 and 500 (AMPS[])
 *   pass F  sawtooth -> a second svfilter, left = LowPass, right = Output:
 *           the settings in SAWFILT[] (Shock Wave's cockpit patch and the
 *           beep Operation JumpGate plays with it)
 *   pass G  noise alone at full level, NOISE_STEPS steps (its spectrum)
 *   pass H  noise -> svfilter started afresh for each step (StopInstrument,
 *           StartInstrument), left = LowPass, right = BandPass: RESTART[]
 *           (how fast an undamped filter rings up from a quiet input)
 * Everything is set with TweakRawKnob (raw DSP values), as Shock Wave does.
 */
#include "../../../tests/guest/pf.h"
SWI_FN(Item, OpenItem, 0x10005, (Item i, void* args))
/* No writable globals and no tables of pointers: the program has no
 * relocations (see crt0.S), so state lives on main's stack. */

void* memset(void* d, int v, unsigned n) { u8* p = d; while (n--) *p++ = (u8)v; return d; }
void* memcpy(void* d, const void* s, unsigned n) { u8* p = d; const u8* q = s; while (n--) *p++ = *q++; return d; }

SWI_FN(s32, StartInstrument,    0x40001, (Item ins, TagArg* tags))
SWI_FN(s32, StopInstrument,     0x40003, (Item ins, TagArg* tags))
SWI_FN(s32, ConnectInstruments, 0x40008, (Item src, const char* sn, Item dst, const char* dn))
SWI_FN(s32, TweakRawKnob,       0x40011, (Item knob, s32 value))

#define LoadInstrument(n, d, p)   ((Item (*)(const char*, Item, u32))st->ab[-10])(n, d, p)
#define GrabKnob(i, n)            ((Item (*)(Item, const char*))st->ab[-4])(i, n)

#define STEP   13230   /* 0.3 s */
#define SETTLE 4410    /* 0.1 s */

static const s32 RES[]  = {0, 0x1000, 0x3C24, 0x6000, 0x7FFF, -32000, -0x4000};
static const s32 FREQ[] = {124, 250, 500, 1000, 2000, 3000, 4000, 6000, 8000, 12000, 16000, 24000, 32767};
static const s32 SAWF[] = {300, 500, 880, 2000, 6000, 13111, 20000};
static const s32 NOISEA[] = {0x7FFF, 0x1000, 500};
static const s32 AMPS[]   = {0x7FFF, 0x0800, 500};
/* saw frequency, saw amplitude, filter frequency, filter resonance */
static const s32 SAWFILT[][4] = {
    {880, 0x7FFF, 3000, 0}, {880, 0x1B77, 3000, 0}, {880, 0x0800, 3000, 0},
    {13111, 0x1B77, 3000, 0}, {13111, 0x1B77, 8000, 0}, {880, 0x1B77, 3000, 15396}, {13111, 0x7FFF, 3000, 0},
};
#define NOISE_STEPS 5
/* resonance, frequency, noise amplitude */
static const s32 RESTART[][3] = {
    {0, 4000, 500}, {-32000, 4000, 500}, {0, 1000, 500}, {0, 12000, 500},
    {-32000, 4000, 0x0800}, {0, 4000, 0}, {0x1000, 4000, 500},
};

struct State {
    volatile u32 marker[3];     /* "PROBESTATE": found in a memory dump */
    volatile u32 step, ab_addr, mix, svf, frames;
    Item knoise;
    void** ab;
    Item gain[2][8];
};

/* The clock. GetAudioFrameCount and SampleSystemTime are not in the
 * reference emulator's BIOS (calling them ends the task), so time is a counted
 * loop: steady on an emulator (SPIN per frame is approximate). The
 * analysis finds the real lengths from the sync markers in the sound. */
#ifndef SPIN
#define SPIN 60
#endif
static void wait_frames(u32 n) {
    for (u32 i = n * SPIN; i; --i) __asm__ volatile("");
}

static void gains(struct State* st, int l, int r) {   /* one input on the left, one on the right; -1 = none */
    for (int i = 0; i < 8; ++i) {
        TweakRawKnob(st->gain[0][i], i == l ? 0x2000 : 0);
        TweakRawKnob(st->gain[1][i], i == r ? 0x2000 : 0);
    }
}

/* Sync marker: 0.05 s silence, 0.1 s full noise on both sides, 0.05 s
 * silence, then the given inputs. Lets the analysis find each row. */
static void sync_mark(struct State* st, int l, int r) {
    TweakRawKnob(st->knoise, 0x7FFF);
    gains(st, -1, -1); wait_frames(2205);
    gains(st, 5, 5);   wait_frames(4410);
    gains(st, -1, -1); wait_frames(2205);
    gains(st, l, r);
}

int main(int argc, char** argv, void** kb) {
    (void)argc; (void)argv;
    struct State S, *st = &S;
    memset(st, 0, sizeof S);
    st->marker[0] = 0x50524F42; st->marker[1] = 0x45535441; st->marker[2] = 0x54450000;
    TagArg ft[2];
    ft[0].tag = 1; ft[0].arg = (u32)"audio"; ft[1].tag = 0; ft[1].arg = 0;
    /* As the games' own OpenAudioFolio() does: FindItem, then OpenItem.
     * (The console's kernel hangs on FindAndOpenItem for a folio here.) */
    Item folio = OpenItem(FindItem(NODE_ID(1, 4), ft), 0);
    st->ab = (void**)((void* (*)(Item))kb[-12])(folio);
    st->step = 1; st->ab_addr = (u32)st->ab;
    if (!st->ab) return 1;
    Item mix = LoadInstrument("mixer8x2.dsp", 0, 100);
    Item noi = LoadInstrument("noise.dsp", 0, 100);
    Item svf = LoadInstrument("svfilter.dsp", 0, 100);
    Item saw = LoadInstrument("sawtooth.dsp", 0, 100);
    Item sv2 = LoadInstrument("svfilter.dsp", 0, 100);
    st->step = 2; st->mix = (u32)mix; st->svf = (u32)svf; st->frames = (u32)noi; st->ab_addr = (u32)saw;
    if (mix <= 0 || noi <= 0 || svf <= 0 || saw <= 0 || sv2 <= 0) return 2;
    char ln[12], rn[12];
    memcpy(ln, "LeftGain0", 10); memcpy(rn, "RightGain0", 11);
    for (int i = 0; i < 8; ++i) {
        ln[8] = (char)('0' + i); rn[9] = (char)('0' + i);
        st->gain[0][i] = GrabKnob(mix, ln); st->gain[1][i] = GrabKnob(mix, rn);
    }
    ConnectInstruments(noi, "Output", svf, "Input");
    ConnectInstruments(svf, "LowPass", mix, "Input0");
    ConnectInstruments(svf, "BandPass", mix, "Input1");
    ConnectInstruments(svf, "HighPass", mix, "Input2");
    ConnectInstruments(svf, "Output", mix, "Input3");
    ConnectInstruments(saw, "Output", mix, "Input4");
    ConnectInstruments(noi, "Output", mix, "Input5");
    ConnectInstruments(saw, "Output", sv2, "Input");
    ConnectInstruments(sv2, "Output", mix, "Input6");
    ConnectInstruments(sv2, "LowPass", mix, "Input7");
    Item k2res = GrabKnob(sv2, "Resonance"), k2frq = GrabKnob(sv2, "Frequency"), k2a = GrabKnob(sv2, "Amplitude");
    TweakRawKnob(k2a, 0x7FFF);
    Item kres = GrabKnob(svf, "Resonance"), kfrq = GrabKnob(svf, "Frequency"), kfa = GrabKnob(svf, "Amplitude");
    Item ksf = GrabKnob(saw, "Frequency"), ksa = GrabKnob(saw, "Amplitude"), kna = GrabKnob(noi, "Amplitude");
    st->knoise = kna;
    TweakRawKnob(kfa, 0x7FFF); TweakRawKnob(kna, 0x7FFF); TweakRawKnob(ksa, 0x7FFF);
    gains(st, -1, -1);
    StartInstrument(mix, 0); StartInstrument(noi, 0); StartInstrument(svf, 0); StartInstrument(saw, 0); StartInstrument(sv2, 0);
    TweakRawKnob(ksf, 0);
    st->step = 3;
    wait_frames(44100);                       /* lead-in silence */
    st->step = 4;
    gains(st, 5, 5); wait_frames(11025);          /* marker: noise on both */
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 0) gains(st, 0, 1); else gains(st, 2, 3);
        for (unsigned r = 0; r < sizeof RES / sizeof RES[0]; ++r) {
            sync_mark(st, pass == 0 ? 0 : 2, pass == 0 ? 1 : 3);
            for (unsigned f = 0; f < sizeof FREQ / sizeof FREQ[0]; ++f) {
                TweakRawKnob(kres, RES[r]); TweakRawKnob(kfrq, FREQ[f]);
                wait_frames(STEP);
            }
        }
    }
    sync_mark(st, 4, 4);
    for (unsigned f = 0; f < sizeof SAWF / sizeof SAWF[0]; ++f) { TweakRawKnob(ksf, SAWF[f]); wait_frames(STEP); }
    TweakRawKnob(ksf, 880); TweakRawKnob(ksa, 0x1B77); wait_frames(STEP);
    TweakRawKnob(ksa, 0x0800); wait_frames(STEP);
    TweakRawKnob(ksf, 0);
    sync_mark(st, 5, 5);
    for (unsigned a = 0; a < sizeof NOISEA / sizeof NOISEA[0]; ++a) { TweakRawKnob(kna, NOISEA[a]); wait_frames(STEP); }
    sync_mark(st, 0, 3);
    TweakRawKnob(kfrq, 4000);
    for (int r = 0; r < 2; ++r) {
        TweakRawKnob(kres, r ? 0x7FFF : 0);
        for (int a = 0; a < 2; ++a) {
            TweakRawKnob(kfa, a ? 0x2000 : 0x7FFF);
            for (unsigned n = 0; n < sizeof AMPS / sizeof AMPS[0]; ++n) { TweakRawKnob(kna, AMPS[n]); wait_frames(STEP); }
        }
    }
    TweakRawKnob(kfa, 0x7FFF);
    sync_mark(st, 7, 6);
    for (unsigned k = 0; k < sizeof SAWFILT / sizeof SAWFILT[0]; ++k) {
        TweakRawKnob(ksf, SAWFILT[k][0]); TweakRawKnob(ksa, SAWFILT[k][1]);
        TweakRawKnob(k2frq, SAWFILT[k][2]); TweakRawKnob(k2res, SAWFILT[k][3]);
        wait_frames(STEP);
    }
    TweakRawKnob(ksf, 0);
    sync_mark(st, 5, 5);
    wait_frames(NOISE_STEPS * STEP);
    sync_mark(st, 0, 1);
    for (unsigned k = 0; k < sizeof RESTART / sizeof RESTART[0]; ++k) {
        StopInstrument(svf, 0);
        TweakRawKnob(kres, RESTART[k][0]); TweakRawKnob(kfrq, RESTART[k][1]); TweakRawKnob(kna, RESTART[k][2]);
        StartInstrument(svf, 0);
        wait_frames(STEP);
    }
    gains(st, -1, -1);
    st->step = 5;
    for (;;) wait_frames(44100);
    return 0;
}

/* mondoprobe.c - plays Shockwave 2's patch instrument (PXSW2MondoPatch:
 * noise + sawtooth -> add -> svfilter) at known settings, set with TweakKnob
 * as the game does, so a recording of the console shows how each setting
 * sounds. Built with the patch file from the user's own disc
 * (build.sh OUTDIR --mondo FILE); never committed or shared.
 *
 * After a 1 s lead-in and a 0.25 s noise marker, one sync marker (see
 * probe.c), then the steps in STEPS[], MSTEP frames each, patch on both sides.
 */
#include "../../../tests/guest/pf.h"
SWI_FN(Item, OpenItem, 0x10005, (Item i, void* args))

void* memset(void* d, int v, unsigned n) { u8* p = d; while (n--) *p++ = (u8)v; return d; }
void* memcpy(void* d, const void* s, unsigned n) { u8* p = d; const u8* q = s; while (n--) *p++ = *q++; return d; }

SWI_FN(s32, TweakKnob,          0x40000, (Item knob, s32 value))
SWI_FN(s32, StartInstrument,    0x40001, (Item ins, TagArg* tags))
SWI_FN(s32, ConnectInstruments, 0x40008, (Item src, const char* sn, Item dst, const char* dn))
SWI_FN(s32, TweakRawKnob,       0x40011, (Item knob, s32 value))

#define LoadInstrument(n, d, p)      ((Item (*)(const char*, Item, u32))st->ab[-10])(n, d, p)
#define GrabKnob(i, n)               ((Item (*)(Item, const char*))st->ab[-4])(i, n)
#define DefineInsTemplate(a, l, d, n) ((Item (*)(const void*, s32, Item, const char*))st->ab[-26])(a, l, d, n)
#define AllocInstrument(t, pri)      ((Item (*)(Item, u32))st->ab[-2])(t, pri)

extern const u8 mondo_ins[], mondo_ins_end[];

#define MSTEP 22050
/* NoiseAmp, SawFreq, SawAmp, FilterFreq, FilterRes, FilterAmp */
static const s32 STEPS[][6] = {
    {0, 2000, 20000, 32767, 32767, 2708},     /* the cockpit start-up sweep's settings */
    {0, 4000, 20000, 32767, 32767, 2708},
    {0, 8000, 20000, 32767, 32767, 2708},
    {0, 8000, 20000, 8000, 32767, 2708},
    {0, 8000, 20000, 20000, 32767, 2708},
    {0, 8000, 20000, 20000, 4091, 2708},
    {32767, 0, 0, 20000, 32767, 4000},        /* noise alone */
    {32767, 0, 0, 13234, 4091, 4000},         /* the C button's settings */
    {32767, 0, 0, 65535, 65535, 4000},
    {32767, 8000, 22000, 20000, 32767, 4000}, /* the A button's tail */
    {0, 8000, 22000, 20000, 32767, 4000},
    {0, 8000, 22000, 20000, 32767, 65535},
    {65535, 0, 0, 20000, 32767, 4000},
    {0, 40000, 20000, 65535, 32767, 2708},
    {0, 2000, 40000, 32767, 32767, 2708},
};
static const char* const NAMES = "NoiseAmp\0SawFreq\0SawAmp\0FilterFreq\0FilterRes\0FilterAmp\0";

struct State {
    volatile u32 marker[3];
    volatile u32 step, a, b;
    void** ab;
    Item gain[2][8];
    Item knoise;
    Item k[6];
};

static void wait_frames(u32 n) { for (u32 i = n * 60; i; --i) __asm__ volatile(""); }   /* see probe.c */
static void gains(struct State* st, int l, int r) {
    for (int i = 0; i < 8; ++i) {
        TweakRawKnob(st->gain[0][i], i == l ? 0x2000 : 0);
        TweakRawKnob(st->gain[1][i], i == r ? 0x2000 : 0);
    }
}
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
    st->ab = (void**)((void* (*)(Item))kb[-12])(OpenItem(FindItem(NODE_ID(1, 4), ft), 0));
    st->step = 1;
    if (!st->ab) return 1;
    Item mix = LoadInstrument("mixer8x2.dsp", 0, 100);
    Item noi = LoadInstrument("noise.dsp", 0, 100);
    Item tm = DefineInsTemplate(mondo_ins, mondo_ins_end - mondo_ins, 0, "SW2MondoPatch.ins");
    Item im = AllocInstrument(tm, 100);
    st->step = 2; st->a = (u32)tm; st->b = (u32)im;
    if (mix <= 0 || noi <= 0 || im <= 0) return 2;
    char ln[12], rn[12];
    memcpy(ln, "LeftGain0", 10); memcpy(rn, "RightGain0", 11);
    for (int i = 0; i < 8; ++i) {
        ln[8] = (char)('0' + i); rn[9] = (char)('0' + i);
        st->gain[0][i] = GrabKnob(mix, ln); st->gain[1][i] = GrabKnob(mix, rn);
    }
    ConnectInstruments(im, "Output", mix, "Input0");
    ConnectInstruments(noi, "Output", mix, "Input5");
    st->knoise = GrabKnob(noi, "Amplitude");
    const char* n = NAMES;
    for (int i = 0; i < 6; ++i) { st->k[i] = GrabKnob(im, n); while (*n) ++n; ++n; }
    gains(st, -1, -1);
    StartInstrument(mix, 0); StartInstrument(noi, 0);
    st->step = 3;
    wait_frames(44100);
    gains(st, 5, 5); wait_frames(11025);
    sync_mark(st, 0, 0);
    StartInstrument(im, 0);
    for (unsigned s = 0; s < sizeof STEPS / sizeof STEPS[0]; ++s) {
        for (int i = 0; i < 6; ++i) TweakKnob(st->k[i], STEPS[s][i]);
        wait_frames(MSTEP);
    }
    gains(st, -1, -1);
    st->step = 4;
    for (;;) wait_frames(44100);
    return 0;
}

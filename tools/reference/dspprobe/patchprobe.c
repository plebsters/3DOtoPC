/* patchprobe.c - plays a game's own patch instruments (.pch.ins) at known
 * settings, so a recording of the console (the reference emulator) shows how
 * they sound. Built with the patch files of a disc the user owns
 * (build.sh --patches DIR); the built program, like the disc, is never
 * committed or shared.
 *
 * Layout (44.1 kHz frames), after a 1 s lead-in and a 0.25 s noise marker;
 * each pass starts with a sync marker (see probe.c):
 *   pass 1  Cockpit.pch: COCKPIT[] (knobs, or StartInstrument tags as the
 *           game does), PSTEP frames each
 *   pass 2  TravelInst.pch: TRAVEL[], PSTEP frames each
 *   pass 3  PlayerShot.pch: SHOTS shots, SHOT_GAP frames apart, started as
 *           Shock Wave starts them; then 1 s
 * The patch goes to both sides.
 */
#include "../../../tests/guest/pf.h"
SWI_FN(Item, OpenItem, 0x10005, (Item i, void* args))

void* memset(void* d, int v, unsigned n) { u8* p = d; while (n--) *p++ = (u8)v; return d; }
void* memcpy(void* d, const void* s, unsigned n) { u8* p = d; const u8* q = s; while (n--) *p++ = *q++; return d; }

SWI_FN(s32, StartInstrument,    0x40001, (Item ins, TagArg* tags))
SWI_FN(s32, StopInstrument,     0x40003, (Item ins, TagArg* tags))
SWI_FN(s32, ConnectInstruments, 0x40008, (Item src, const char* sn, Item dst, const char* dn))
SWI_FN(s32, TweakRawKnob,       0x40011, (Item knob, s32 value))

#define LoadInstrument(n, d, p)      ((Item (*)(const char*, Item, u32))st->ab[-10])(n, d, p)
#define GrabKnob(i, n)               ((Item (*)(Item, const char*))st->ab[-4])(i, n)
#define DefineInsTemplate(a, l, d, n) ((Item (*)(const void*, s32, Item, const char*))st->ab[-26])(a, l, d, n)
#define AllocInstrument(t, pri)      ((Item (*)(Item, u32))st->ab[-2])(t, pri)

/* The patch files, linked in by build.sh (patches.S). */
extern const u8 cockpit_ins[], cockpit_ins_end[], travel_ins[], travel_ins_end[], shot_ins[], shot_ins_end[];

#define PSTEP    22050   /* 0.5 s */
#define SHOTS    8
#define SHOT_GAP 13230   /* 0.3 s */
#define AF_TAG_AMPLITUDE 10
#define AF_TAG_RATE      11

/* Frequency, Amplitude, FilterCutoff, FilterRes; tags: start with
 * AF_TAG_AMPLITUDE = Amplitude and AF_TAG_RATE = Frequency instead of the knobs. */
static const s32 COCKPIT[][5] = {
    {880, 0x7FFF, 3000, 0, 0},
    {13111, 7031, 32767, 0, 1},     /* Shock Wave's and JumpGate's beep, as the game starts it */
    {13111, 7031, 32767, 0, 0},
    {14894, 7031, 32767, 0, 0},
    {6000, 10239, 32767, 0, 0},
    {500, 6250, 32767, 0, 0},
    {880, 3755, 32767, 0, 0},
    {13111, 7031, 3000, 0, 0},
};
/* Frequency, Amplitude, FilterCutoff, FilterRes */
static const s32 TRAVEL[][4] = {
    {32767, 28671, 475, 9600},      /* the engine in flight */
    {100, 455, 475, -32768},
    {32767, 32767, 124, 15396},     /* the patch's defaults */
    {32767, 28671, 2000, 9600},
};

struct State {
    volatile u32 marker[3];
    volatile u32 step, a, b, c, d;
    void** ab;
    Item gain[2][8];
    Item knoise;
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
static Item knob(struct State* st, Item ins, const char* name) { return GrabKnob(ins, name); }

int main(int argc, char** argv, void** kb) {
    (void)argc; (void)argv;
    struct State S, *st = &S;
    memset(st, 0, sizeof S);
    st->marker[0] = 0x50524F42; st->marker[1] = 0x45535441; st->marker[2] = 0x54450000;
    TagArg ft[2];
    ft[0].tag = 1; ft[0].arg = (u32)"audio"; ft[1].tag = 0; ft[1].arg = 0;
    Item folio = OpenItem(FindItem(NODE_ID(1, 4), ft), 0);
    st->ab = (void**)((void* (*)(Item))kb[-12])(folio);
    st->step = 1;
    if (!st->ab) return 1;
    Item mix = LoadInstrument("mixer8x2.dsp", 0, 100);
    Item noi = LoadInstrument("noise.dsp", 0, 100);
    Item tc = DefineInsTemplate(cockpit_ins, cockpit_ins_end - cockpit_ins, 0, "Cockpit.pch.ins");
    Item tt = DefineInsTemplate(travel_ins, travel_ins_end - travel_ins, 0, "TravelInst.pch.ins");
    Item ts = DefineInsTemplate(shot_ins, shot_ins_end - shot_ins, 0, "PlayerShot.pch.ins");
    Item ic = AllocInstrument(tc, 100), it = AllocInstrument(tt, 100), is = AllocInstrument(ts, 100);
    st->step = 2; st->a = (u32)tc; st->b = (u32)ic; st->c = (u32)it; st->d = (u32)is;
    if (mix <= 0 || noi <= 0 || ic <= 0 || it <= 0 || is <= 0) return 2;
    char ln[12], rn[12];
    memcpy(ln, "LeftGain0", 10); memcpy(rn, "RightGain0", 11);
    for (int i = 0; i < 8; ++i) {
        ln[8] = (char)('0' + i); rn[9] = (char)('0' + i);
        st->gain[0][i] = GrabKnob(mix, ln); st->gain[1][i] = GrabKnob(mix, rn);
    }
    ConnectInstruments(ic, "Output", mix, "Input0");
    ConnectInstruments(it, "Output", mix, "Input1");
    ConnectInstruments(is, "Output", mix, "Input2");
    ConnectInstruments(noi, "Output", mix, "Input5");
    st->knoise = GrabKnob(noi, "Amplitude");
    gains(st, -1, -1);
    StartInstrument(mix, 0); StartInstrument(noi, 0);
    st->step = 3;
    wait_frames(44100);
    gains(st, 5, 5); wait_frames(11025);

    Item cf = knob(st, ic, "Frequency"), ca = knob(st, ic, "Amplitude"), cc = knob(st, ic, "FilterCutoff"), cr = knob(st, ic, "FilterRes");
    sync_mark(st, 0, 0);
    for (unsigned k = 0; k < sizeof COCKPIT / sizeof COCKPIT[0]; ++k) {
        TweakRawKnob(cc, COCKPIT[k][2]); TweakRawKnob(cr, COCKPIT[k][3]);
        if (COCKPIT[k][4]) {
            TagArg t[3];
            t[0].tag = AF_TAG_AMPLITUDE; t[0].arg = (u32)COCKPIT[k][1];
            t[1].tag = AF_TAG_RATE;      t[1].arg = (u32)COCKPIT[k][0];
            t[2].tag = 0; t[2].arg = 0;
            StartInstrument(ic, t);
        } else {
            TweakRawKnob(cf, COCKPIT[k][0]); TweakRawKnob(ca, COCKPIT[k][1]);
            StartInstrument(ic, 0);
        }
        wait_frames(PSTEP);
    }
    StopInstrument(ic, 0);
    st->step = 4;

    Item tf = knob(st, it, "Frequency"), ta = knob(st, it, "Amplitude"), tcu = knob(st, it, "FilterCutoff"), tr = knob(st, it, "FilterRes");
    sync_mark(st, 1, 1);
    StartInstrument(it, 0);
    for (unsigned k = 0; k < sizeof TRAVEL / sizeof TRAVEL[0]; ++k) {
        TweakRawKnob(tf, TRAVEL[k][0]); TweakRawKnob(ta, TRAVEL[k][1]);
        TweakRawKnob(tcu, TRAVEL[k][2]); TweakRawKnob(tr, TRAVEL[k][3]);
        wait_frames(PSTEP);
    }
    StopInstrument(it, 0);
    st->step = 5;

    sync_mark(st, 2, 2);
    TweakRawKnob(knob(st, is, "Resonance"), -32000);
    TweakRawKnob(knob(st, is, "NoiseFreq"), 500);
    TweakRawKnob(knob(st, is, "BasePitch"), 32767);
    TweakRawKnob(knob(st, is, "BaseAmplitude"), 4095);
    for (int k = 0; k < SHOTS; ++k) {
        TagArg t[3];
        t[0].tag = AF_TAG_AMPLITUDE; t[0].arg = 32767;
        t[1].tag = AF_TAG_RATE;      t[1].arg = 32768;
        t[2].tag = 0; t[2].arg = 0;
        StartInstrument(is, t);
        wait_frames(SHOT_GAP);
    }
    wait_frames(44100);
    gains(st, -1, -1);
    st->step = 6;
    for (;;) wait_frames(44100);
    return 0;
}

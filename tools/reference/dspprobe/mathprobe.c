/* mathprobe.c - calls the 3DO's own Operamath routines with known inputs and
 * leaves the inputs and results in memory, where a memory dump of the
 * reference emulator (ref_runner --dump) finds them by their marker.
 * Black-box measurement: the program only calls the folio and its SWIs, as a
 * game does; tools/reference/dspprobe/mathcheck.py compares the results with
 * the runtime's formulas.
 *
 * Record per case (CASE_WORDS words): a, b, c, then
 *   MulSF16(a,b) MulUF16(a,b) DivSF16(a,b) DivUF16(a,b) RecipSF16(a) RecipUF16(a)
 *   Dot3_F16(v,w) MulScalarF16(v,b)[3] MulVec3Mat33_F16(v,m)[3] Cross3_F16(v,w)[3]
 *   MulManyF16(v,w)[3] AbsVec3_F16(v)
 * with v = (a, b, c), w = (b, c, a) and m[k] = the case's nine matrix words
 * (stored after the results).
 */
#include "../../../tests/guest/pf.h"
SWI_FN(Item, OpenItem, 0x10005, (Item i, void* args))

void* memset(void* d, int v, unsigned n) { u8* p = d; while (n--) *p++ = (u8)v; return d; }

SWI_FN(s32, MulVec3Mat33_F16, 0x50000, (s32* dest, s32* vec, s32* mat))
SWI_FN(s32, MulManyF16,       0x50005, (s32* dest, s32* a, s32* b, s32 n))
SWI_FN(s32, MulScalarF16,     0x50006, (s32* dest, s32* src, s32 scalar, s32 n))
SWI_FN(s32, Dot3_F16,         0x5000C, (s32* a, s32* b))
SWI_FN(s32, Cross3_F16,       0x5000E, (s32* dest, s32* a, s32* b))
SWI_FN(s32, AbsVec3_F16,      0x5000F, (s32* v))

#define N 100
#define CASE_WORDS (3 + 6 + 1 + 3 + 3 + 3 + 3 + 1 + 9)

struct State {
    volatile u32 marker[3];     /* "MATHPROBE\0\0\0": found in a memory dump */
    volatile u32 step, count;
    s32 rec[N * CASE_WORDS];
};

static u32 rnd(u32* s) { u32 x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; *s = x; return x; }
/* Values of all sizes and both signs: a random word shifted right by 4-27. */
static s32 val(u32* s) {
    /* masks, not %: the ARM60 has no long multiply for the compiler's
     * division by a constant */
    u32 r = rnd(s), q = rnd(s), sh = 4 + ((q >> 8) & 15) + ((q >> 16) & 7);
    s32 v = (s32)(r >> sh);
    if (rnd(s) & 1) v = -v;
    return v;
}

int main(int argc, char** argv, void** kb) {
    (void)argc; (void)argv;
    struct State S, *st = &S;
    memset(st, 0, sizeof S);
    st->marker[0] = 0x4D415448; st->marker[1] = 0x50524F42; st->marker[2] = 0x45000000;
    TagArg ft[2];
    ft[0].tag = 1; ft[0].arg = (u32)"Operamath"; ft[1].tag = 0; ft[1].arg = 0;
    Item folio = OpenItem(FindItem(NODE_ID(1, 4), ft), 0);
    void** mb = (void**)((void* (*)(Item))kb[-12])(folio);
    st->step = 1;
    if (!mb) { st->step = 0xDEAD; for (;;) {} }
    u32 seed = 0x1234567;
    for (int i = 0; i < N; ++i) {
        s32* r = &st->rec[i * CASE_WORDS];
        s32 a = val(&seed), b = val(&seed), c = val(&seed);
        if (b == 0) b = 1;
        if (a == 0) a = 3;
        r[0] = a; r[1] = b; r[2] = c;
        r[3] = ((s32 (*)(s32, s32))mb[-2])(a, b);
        r[4] = (s32)((u32 (*)(u32, u32))mb[-1])((u32)a, (u32)b);
        r[5] = ((s32 (*)(s32, s32))mb[-5])(a, b);
        r[6] = (s32)((u32 (*)(u32, u32))mb[-3])((u32)a, (u32)b);
        r[7] = ((s32 (*)(s32))mb[-8])(a);
        r[8] = (s32)((u32 (*)(u32))mb[-7])((u32)a);
        s32 v[3], w[3], o[3];
        v[0] = a; v[1] = b; v[2] = c;
        w[0] = b; w[1] = c; w[2] = a;
        r[9] = Dot3_F16(v, w);
        MulScalarF16(o, v, b, 3); r[10] = o[0]; r[11] = o[1]; r[12] = o[2];
        s32* m = &r[CASE_WORDS - 9];
        for (int k = 0; k < 9; ++k) m[k] = val(&seed) >> 8;   /* matrix entries up to about +-128.0 */
        MulVec3Mat33_F16(o, v, m); r[13] = o[0]; r[14] = o[1]; r[15] = o[2];
        Cross3_F16(o, v, w); r[16] = o[0]; r[17] = o[1]; r[18] = o[2];
        MulManyF16(o, v, w, 3); r[19] = o[0]; r[20] = o[1]; r[21] = o[2];
        r[22] = AbsVec3_F16(v);
        st->count = (u32)(i + 1);
    }
    st->step = 2;
    for (;;) {}     /* stay put: the dump is taken a few seconds in */
}

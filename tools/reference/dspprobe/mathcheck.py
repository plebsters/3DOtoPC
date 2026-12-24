"""mathcheck.py - compares the 3DO's Operamath results, left in a memory dump of
the reference emulator by mathprobe.c, with the runtime's formulas.

    python3 mathcheck.py dram.bin
"""
import math
import sys

import numpy as np

N, CW = 100, 32
NAMES = ["MulSF16", "MulUF16", "DivSF16", "DivUF16", "RecipSF16", "RecipUF16", "Dot3",
         "MulScalar0", "MulScalar1", "MulScalar2", "MulVec3Mat33_0", "MulVec3Mat33_1", "MulVec3Mat33_2",
         "Cross3_0", "Cross3_1", "Cross3_2", "MulMany0", "MulMany1", "MulMany2", "AbsVec3"]


def s32(x): return ((x + 2**31) % 2**32) - 2**31
def u32(x): return x % 2**32


def sdiv(a, b):
    if b == 0: return -2**31 if a < 0 else 2**31 - 1
    n = a * 65536
    q = abs(n) // abs(b) * (1 if (n < 0) == (b < 0) else -1)   # toward zero, as C++
    return max(-2**31, min(2**31 - 1, q))


def udiv(a, b):
    if b == 0: return 0xFFFFFFFF
    q = (a << 16) // b
    return min(q, 0xFFFFFFFF)


def ours(r):
    a, b, c = r[0], r[1], r[2]
    m = r[CW - 9:]
    v, w = [a, b, c], [b, c, a]
    out = [s32((a * b) >> 16), u32((u32(a) * u32(b)) >> 16), s32(sdiv(a, b)), udiv(u32(a), u32(b)),
           s32(sdiv(0x10000, a)), udiv(0x10000, u32(a)), s32(sum(x * y for x, y in zip(v, w)) >> 16)]
    out += [s32((x * b) >> 16) for x in v]
    out += [s32(sum(v[j] * m[j * 3 + i] for j in range(3)) >> 16) for i in range(3)]
    out += [s32((v[1] * w[2] - v[2] * w[1]) >> 16), s32((v[2] * w[0] - v[0] * w[2]) >> 16), s32((v[0] * w[1] - v[1] * w[0]) >> 16)]
    out += [s32((x * y) >> 16) for x, y in zip(v, w)]
    out += [u32(int(min(math.sqrt(sum((x / 65536.0) ** 2 for x in v)) * 65536.0, 4294967295.0)))]
    return out


def main():
    w = np.frombuffer(open(sys.argv[1], 'rb').read(), '<u4').astype(np.int64)
    idx = [i for i in np.flatnonzero((w[:-2] == 0x4D415448) & (w[1:-1] == 0x50524F42)) if w[i + 3] == 2]
    if not idx: sys.exit("no finished probe record in the dump")
    base = idx[-1] + 5
    recs = [[int(s32(int(x))) for x in w[base + k * CW: base + (k + 1) * CW]] for k in range(N)]
    unsigned = {"MulUF16", "DivUF16", "RecipUF16", "AbsVec3"}
    stats = {n: [0, []] for n in NAMES}
    for r in recs:
        mine = ours(r)
        cons = r[3:3 + len(NAMES)]
        for n, x, y in zip(NAMES, mine, cons):
            if n in unsigned: y = u32(y); x = u32(x)
            if x != y:
                stats[n][0] += 1
                stats[n][1].append((r[0], r[1], r[2], y, x))
    for n in NAMES:
        bad, ex = stats[n]
        print(f"{n:16s} {N - bad:3d}/{N} match" + ("" if not bad else
              "   e.g. a=%d b=%d c=%d console=%d ours=%d" % ex[0]))


if __name__ == "__main__":
    main()

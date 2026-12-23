#!/usr/bin/env python3
"""Measure the spectrum of the console's noise.dsp for the runtime's noise.

    noise_psd.py probe-recording.wav [more recordings...]

The console's noise is far from white: it is nearly periodic (samples 926
apart are 94% alike) and its spectrum is lumpy, with little below 250 Hz.
This prints its power spectrum in 1/24-octave bins from 20 Hz (dB, relative to
the mean above 1 kHz) as a C++ initialiser; the runtime shapes white noise
with it (console_noise in audio.cpp).
"""
import sys
import numpy as np
sys.path.insert(0, __import__("os").path.dirname(__file__))
import analyze as A

segs = []
for path in sys.argv[1:]:
    x, fs = A.load(path)
    ch = [a for a, b in A.markers(x)]
    d = (ch[13] - ch[0]) / 13
    sc = d / (13 * A.STEP + 2 * A.SYNC_SIL + A.SYNC_NOISE)
    st = A.STEP * sc
    first = lambda m: m + (A.SYNC_NOISE + A.SYNC_SIL) * sc
    segs.append(x[int(first(ch[15]) + 0.2 * st):int(first(ch[15]) + 0.95 * st), 0])
    if len(ch) == 19:
        segs.append(x[int(first(ch[18]) + 0.2 * st):int(first(ch[18]) + (A.NOISE_STEPS - 0.05) * st), 0])
n = 8192
w = np.hanning(n)
P = 0
k = 0
for s in segs:
    for i in range(0, len(s) - n, n // 4):
        P = P + np.abs(np.fft.rfft((s[i:i + n] - s[i:i + n].mean()) * w)) ** 2
        k += 1
P /= k
f = np.fft.rfftfreq(n, 1 / fs)
ref = P[(f > 1000) & (f < 20000)].mean()
edges = 20 * 2 ** (np.arange(0, 243) / 24)
vals = []
for a, b in zip(edges, edges[1:]):
    m = (f >= a) & (f < b)
    if not m.any():   # narrower than a bin: the nearest bin
        m = np.abs(f - np.sqrt(a * b)) == np.abs(f - np.sqrt(a * b)).min()
    vals.append(10 * np.log10(P[m].mean() / ref))
print("// %d windows of %d samples; bin i covers 20 x 2^(i/24) Hz upward" % (k, n))
print("static const float kNoisePsdDb[%d] = {" % len(vals))
for i in range(0, len(vals), 12):
    print("    " + ", ".join("%.1ff" % v for v in vals[i:i + 12]) + ",")
print("};")

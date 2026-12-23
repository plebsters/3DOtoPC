#!/usr/bin/env python3
"""Measure the 3DO's DSP blocks from a recording of the DSP probe (probe.c).

    analyze.py sound.wav [--json out.json] [--table]

The probe plays, after a lead-in, sync markers (0.1 s of noise, the same on
both sides, with 0.05 s of silence either side) and fixed-length steps in
between. Its clock is a counted loop, so the real lengths are found from the
markers. For each step the script measures the spectrum of each side; the
filter steps are divided by the spectrum of the plain noise (pass D, first
step) to give the filter's response.

Works on any recording of the probe: the reference emulator's (subtract its
DC offset: done here by removing the median) and a converted game's.
"""
import argparse, json, sys, wave
import numpy as np

STEP, SYNC_SIL, SYNC_NOISE = 13230, 2205, 4410
RES = [0, 0x1000, 0x3C24, 0x6000, 0x7FFF, -32000, -0x4000]
FREQ = [124, 250, 500, 1000, 2000, 3000, 4000, 6000, 8000, 12000, 16000, 24000, 32767]
SAWF = [300, 500, 880, 2000, 6000, 13111, 20000]
SAW_EXTRA = [(880, 0x1B77), (880, 0x0800)]
NOISEA = [0x7FFF, 0x1000, 500]
AMPS = [0x7FFF, 0x0800, 500]
SAWFILT = [(880, 0x7FFF, 3000, 0), (880, 0x1B77, 3000, 0), (880, 0x0800, 3000, 0),
           (13111, 0x1B77, 3000, 0), (13111, 0x1B77, 8000, 0), (880, 0x1B77, 3000, 15396), (13111, 0x7FFF, 3000, 0)]
NOISE_STEPS = 5
BANDS = 2 ** np.arange(np.log2(40), np.log2(20000), 1 / 3)   # 1/3 octave centres


def load(path):
    w = wave.open(path)
    x = np.frombuffer(w.readframes(w.getnframes()), np.int16).reshape(-1, w.getnchannels()).astype(float)
    return x - np.median(x, axis=0), w.getframerate()


def markers(x, hop=441):
    """Runs of loud noise that is the same on both sides, each followed by silence."""
    n = len(x) // hop
    L = x[:n * hop, 0].reshape(n, hop); R = x[:n * hop, 1].reshape(n, hop)
    rms = np.sqrt((L ** 2 + R ** 2).mean(1) / 2)
    same = np.abs(L - R).mean(1) < 0.02 * (np.abs(L).mean(1) + 1)
    quiet = rms < max(20, 0.01 * np.percentile(rms, 95))
    on = same & (rms > 0.2 * np.percentile(rms, 95))
    runs, i = [], 0
    while i < n:
        if on[i]:
            j = i
            while j < n and on[j]: j += 1
            short = (j - i) * hop < 0.25 * 44100   # a marker, not a long step that is the same on both sides
            if short and j + 3 < n and quiet[j:j + 3].any() and (i < 3 or quiet[i - 3:i].any()):
                runs.append((i * hop, j * hop))
            i = j
        else:
            i += 1
    return runs


def spectrum(seg, fs):
    seg = seg - seg.mean()
    win = np.hanning(len(seg))
    f = np.fft.rfftfreq(len(seg), 1 / fs)
    p = np.abs(np.fft.rfft(seg * win)) ** 2 / (win ** 2).sum()
    out = []
    for c in BANDS:
        m = (f >= c / 2 ** (1 / 6)) & (f < c * 2 ** (1 / 6))
        out.append(p[m].mean() if m.any() else 0.0)
    return np.array(out), f, p


def analyze(path):
    x, fs = load(path)
    mk = markers(x)
    # 14 filter rows, then the saw pass and the noise pass: 16 markers;
    # 19 with passes E-G.
    if len(mk) not in (16, 19):
        sys.exit("%s: expected 16 or 19 sync markers, found %d" % (path, len(mk)))
    chain = [a for a, b in mk]
    d = (chain[13] - chain[0]) / 13
    scale = d / (13 * STEP + 2 * SYNC_SIL + SYNC_NOISE)
    step = STEP * scale
    res = {"file": path, "scale": scale, "rows": []}

    def seg(t0):   # the settled part of one step
        return x[int(t0 + 0.4 * step):int(t0 + 0.95 * step)]

    first_step = lambda m: m + (SYNC_NOISE + SYNC_SIL) * scale
    c0, d0 = first_step(chain[14]), first_step(chain[15])
    noise_ref, _, _ = spectrum(seg(d0)[:, 0], fs)
    res["noise_rms"] = [float(seg(d0 + k * step)[:, 0].std()) for k in range(len(NOISEA))]
    for p in range(2):
        for r in range(len(RES)):
            t = first_step(chain[p * len(RES) + r])
            for k in range(len(FREQ)):
                s = seg(t + k * step)
                for side in range(2):
                    sp, _, _ = spectrum(s[:, side], fs)
                    resp = 10 * np.log10((sp + 1e-9) / (noise_ref + 1e-9))
                    out = ["LowPass", "BandPass", "HighPass", "Output"][p * 2 + side]
                    res["rows"].append({"out": out, "res": RES[r], "freq": FREQ[k],
                                        "rms": float(s[:, side].std()), "resp_db": resp.round(2).tolist()})
    saws = []
    for k, sf in enumerate(SAWF + [a for a, _ in SAW_EXTRA]):
        s = seg(c0 + k * step)[:, 0]
        _, f, pw = spectrum(s, fs)
        m = f > 30
        f0 = float(f[m][np.argmax(pw[m])])
        saws.append({"knob": sf, "amp": 0x7FFF if k < len(SAWF) else SAW_EXTRA[k - len(SAWF)][1],
                     "rms": float(s.std()), "peak_hz": f0})
    res["saw"] = saws
    if len(chain) == 19:
        e0, f0_, g0 = first_step(chain[16]), first_step(chain[17]), first_step(chain[18])
        res["amp"] = []
        for k in range(12):
            s = seg(e0 + k * step)
            res["amp"].append({"res": [0, 0x7FFF][k // 6], "filter_amp": [0x7FFF, 0x2000][k // 3 % 2],
                               "noise_amp": AMPS[k % 3], "lowpass_rms": float(s[:, 0].std()), "output_rms": float(s[:, 1].std())})
        res["sawfilt"] = []
        for k, (sf, sa, ff, fr) in enumerate(SAWFILT):
            s = seg(f0_ + k * step)
            _, f, pw = spectrum(s[:, 1], fs)
            top = []
            for i in np.argsort(pw)[::-1]:
                if f[i] > 30 and all(abs(f[i] - t) > 60 for t, _ in top): top.append((float(f[i]), float(10 * np.log10(pw[i] + 1e-9))))
                if len(top) == 5: break
            res["sawfilt"].append({"saw_freq": sf, "saw_amp": sa, "filter_freq": ff, "filter_res": fr,
                                   "lowpass_rms": float(s[:, 0].std()), "output_rms": float(s[:, 1].std()), "peaks": top})
        g = x[int(g0 + 0.2 * step):int(g0 + (NOISE_STEPS - 0.05) * step), 0]
        sp, _, _ = spectrum(g, fs)
        v = g - g.mean()
        res["noise"] = {"rms": float(v.std()), "band_db": (10 * np.log10(sp / sp.mean() + 1e-12)).round(2).tolist(),
                        "autocorr": [float(np.corrcoef(v[:-k], v[k:])[0, 1]) for k in range(1, 9)]}
    res["bands"] = BANDS.round(1).tolist()
    return res


def table(r):
    print("%s: clock scale %.3f, noise rms %s" % (r["file"], r["scale"], ["%.0f" % v for v in r["noise_rms"]]))
    pick = [i for i, c in enumerate(r["bands"]) if c in r["bands"][::3]]
    print("  out      res     freq   rms   response dB at " + " ".join("%6.0f" % r["bands"][i] for i in pick))
    for row in r["rows"]:
        print("  %-8s %6d %6d %6.0f   " % (row["out"], row["res"], row["freq"], row["rms"])
              + " ".join("%6.1f" % row["resp_db"][i] for i in pick))
    for s in r["saw"]:
        print("  saw knob %5d amp %04X: rms %6.0f, strongest %7.1f Hz" % (s["knob"], s["amp"], s["rms"], s["peak_hz"]))
    for a in r.get("amp", []):
        print("  filter res %5d amp %04X, noise amp %04X: LowPass rms %6.0f, Output rms %6.0f"
              % (a["res"], a["filter_amp"], a["noise_amp"], a["lowpass_rms"], a["output_rms"]))
    for a in r.get("sawfilt", []):
        print("  saw %5d amp %04X -> filter %5d res %5d: LowPass rms %6.0f, Output rms %6.0f, peaks %s"
              % (a["saw_freq"], a["saw_amp"], a["filter_freq"], a["filter_res"], a["lowpass_rms"], a["output_rms"],
                 " ".join("%.0f(%.0f)" % p for p in a["peaks"])))
    if "noise" in r:
        n = r["noise"]
        print("  noise rms %.0f, autocorrelation %s" % (n["rms"], " ".join("%.2f" % v for v in n["autocorr"])))
        print("  noise spectrum dB: " + " ".join("%.0f:%.1f" % (b, v) for b, v in zip(r["bands"], n["band_db"])))


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("wav")
    ap.add_argument("--json")
    ap.add_argument("--table", action="store_true")
    a = ap.parse_args()
    r = analyze(a.wav)
    if a.json: json.dump(r, open(a.json, "w"))
    if a.table or not a.json: table(r)

#!/usr/bin/env python3
"""Compare a converted game with the same disc running in the Opera emulator.

Both sides record the same things (see ref_runner.c and TDORT_RECORD): a hash
and a 40x30 thumbnail of every frame, and the sound. This lines the two up by
their sound (or their picture when there's little sound), then reports:

  * frame rate: how many times a second each draws a new picture, over time
  * speed: whether the converted game runs faster or slower than the console
  * picture: how different the matching frames look, with the most different
    moments shown side by side
  * sound: loudness over time, frequency balance, stereo balance, clicks, and
    stretches where one side has sound and the other has none

  compare.py run --game <converted exe> --disc <image> [--frames 1800] [--press SPEC]
                 [--core opera_libretro.so] [--runner ref_runner] [--system <BIOS dir>]
                 [--bios panafz1.bin] --out <report dir>
  compare.py analyze <emulator dir> <converted dir> <report dir>
"""
import argparse
import html
import os
import shutil
import subprocess
import sys
import wave

import numpy as np

TW, TH = 40, 30
HERE = os.path.dirname(os.path.abspath(__file__))


# ---------------------------------------------------------------- loading

class Rec:
    def __init__(self, d):
        self.dir = d
        self.info = {}
        with open(os.path.join(d, "info.txt")) as f:
            for line in f:
                k, _, v = line.rstrip("\n").partition("\t")
                self.info[k] = v
        self.fps = float(self.info.get("fps", 60))
        hashes = []
        with open(os.path.join(d, "frames.tsv")) as f:
            for line in f:
                parts = line.split("\t")
                if len(parts) >= 2:
                    hashes.append(parts[1])
        self.hash = np.array(hashes)
        raw = np.fromfile(os.path.join(d, "thumbs.bin"), dtype=np.uint8)
        n = min(len(raw) // (TW * TH * 3), len(self.hash))
        self.thumbs = raw[: n * TW * TH * 3].reshape(n, TH, TW, 3).astype(np.float32)
        self.hash = self.hash[:n]
        self.n = n
        self.gray = self.thumbs.mean(axis=3).reshape(n, -1)
        path = os.path.join(d, "sound.wav")
        self.audio = np.zeros((0, 2), np.float32)
        self.rate = 44100
        if os.path.exists(path) and os.path.getsize(path) > 44:
            with wave.open(path) as w:
                self.rate = w.getframerate()
                a = np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float32) / 32768.0
                self.audio = a.reshape(-1, w.getnchannels()) if w.getnchannels() > 1 else np.repeat(a[:, None], 2, 1)
            # Remove any constant offset (the emulator's output sits slightly off
            # zero during silence, which would read as a quiet hum).
            from scipy.signal import lfilter
            self.audio = lfilter([1.0, -1.0], [1.0, -0.9995], self.audio, axis=0).astype(np.float32)

    def changes(self):
        """1 where the picture differs from the frame before."""
        c = np.zeros(self.n)
        c[1:] = self.hash[1:] != self.hash[:-1]
        return c

    def duration(self):
        return self.n / self.fps


HOP = 441          # 10 ms at 44.1 kHz


def envelope(audio, rate):
    """Loudness every 10 ms, in dB."""
    hop = int(rate / 100)
    m = audio.mean(axis=1)
    n = len(m) // hop
    if n == 0:
        return np.zeros(0)
    r = np.sqrt((m[: n * hop].reshape(n, hop) ** 2).mean(axis=1) + 1e-10)
    return 20 * np.log10(r)


def xcorr_lag(a, b, max_lag, min_lag=None):
    """Lag L (in samples of a/b) maximising the correlation of a[t+L] with b[t]."""
    if len(a) < 10 or len(b) < 10:
        return 0, 0.0
    a = (a - a.mean()) / (a.std() + 1e-9)
    b = (b - b.mean()) / (b.std() + 1e-9)
    n = 1
    while n < len(a) + len(b):
        n *= 2
    c = np.fft.irfft(np.fft.rfft(a, n) * np.conj(np.fft.rfft(b, n)), n)
    lags = np.concatenate([np.arange(0, max_lag + 1), np.arange(-max_lag, 0)])
    vals = np.concatenate([c[: max_lag + 1], c[n - max_lag:]])
    # Normalise by the overlap so long shifts aren't favoured or penalised.
    overlap = np.array([max(1, min(len(a) - L, len(b)) if L >= 0 else min(len(a), len(b) + L)) for L in lags])
    vals = vals / overlap
    if min_lag is not None:
        vals = np.where(lags >= min_lag, vals, -np.inf)
    i = int(np.argmax(vals))
    return int(lags[i]), float(vals[i])


# ---------------------------------------------------------------- alignment

def align(ref, conv, max_shift_s=40.0):
    """Returns (method, lag_s, corr, local) where ref_time = conv_time + lag."""
    ea, eb = envelope(ref.audio, ref.rate), envelope(conv.audio, conv.rate)
    audio_ok = len(ea) > 200 and len(eb) > 200 and eb.std() > 3 and ea.std() > 3
    # The console is always behind at the start (it boots first): only shifts
    # where the console is later count, or a looping tune matches backwards.
    lag_a, corr_a = xcorr_lag(ea, eb, int(max_shift_s * 100), 0) if audio_ok else (0, 0.0)
    # Picture: brightness per frame resampled to 100 Hz, then refined with thumbnails.
    def bright(r):
        t = np.arange(r.n) / r.fps
        g = r.gray.mean(axis=1)
        tt = np.arange(0, r.duration(), 0.01)
        return np.interp(tt, t, g)
    lag_p, corr_p = xcorr_lag(bright(ref), bright(conv), int(max_shift_s * 100), 0)
    if audio_ok and corr_a > 0.45:
        method, lag, corr = "sound", lag_a / 100.0, corr_a
    else:
        method, lag, corr = "picture", lag_p / 100.0, corr_p
    lag = refine_picture(ref, conv, lag)
    local = local_lags(ref, conv, ea, eb, lag, method)
    return method, lag, corr, local, (lag_a / 100.0, corr_a, lag_p / 100.0, corr_p)


def refine_picture(ref, conv, lag, span=0.25):
    """Fine-tunes the lag (to a frame) by comparing thumbnails."""
    best, best_d = lag, None
    for d in np.arange(-span, span + 1e-9, 1.0 / 60):
        dist = picture_distance(ref, conv, lag + d, step=4)
        if dist is not None and (best_d is None or dist < best_d):
            best, best_d = lag + d, dist
    return float(best)


def picture_distance(ref, conv, lag, step=1, t0=None, t1=None):
    js = np.arange(0, conv.n, step)
    tc = js / conv.fps
    if t0 is not None:
        sel = (tc >= t0) & (tc < t1)
        js, tc = js[sel], tc[sel]
    i = np.round((tc + lag) * ref.fps).astype(int)
    ok = (i >= 0) & (i < ref.n)
    if ok.sum() < 10:
        return None
    return float(np.abs(ref.gray[i[ok]] - conv.gray[js[ok]]).mean())


def local_lags(ref, conv, ea, eb, lag, method, win=8.0, hop=4.0, search=3.0):
    """Lag measured in windows along the converted game's time (for drift)."""
    out = []
    t = 0.0
    while t + win <= conv.duration():
        best = None
        if method == "sound":
            b = eb[int(t * 100): int((t + win) * 100)]
            lo = int((t + lag - search) * 100)
            hi = int((t + lag + search + win) * 100)
            if b.std() > 3 and lo >= 0 and hi <= len(ea):
                a = ea[lo:hi]
                L, c = xcorr_lag(a, b, int(2 * search * 100))
                cand = lo / 100.0 + L / 100.0 - t
                # A best match at the edge of the search is no match.
                if L >= 0 and c > 0.6 and abs(cand - lag) < search - 0.15:
                    best = (cand, c)
        if best is None:
            # picture: minimise thumbnail distance over shifts within the search
            cands = []
            for d in np.arange(-search, search + 1e-9, 2.0 / 60):
                dist = picture_distance(ref, conv, lag + d, step=2, t0=t, t1=t + win)
                if dist is not None:
                    cands.append((dist, lag + d))
            seg = conv.gray[int(t * conv.fps): int((t + win) * conv.fps)]
            # Only a window with movement can be placed: a still picture or a
            # looping one matches many shifts. The best shift must also clearly
            # beat any other more than half a second away.
            motion = float(np.abs(np.diff(seg, axis=0)).mean()) if len(seg) > 1 else 0.0
            if cands and motion > 0.5:
                cands.sort()
                d0, l0 = cands[0]
                others = [d for d, l in cands if abs(l - l0) > 0.5]
                if not others or d0 < 0.7 * min(others):
                    best = (l0, -d0)
        if best is not None:
            out.append((t + win / 2, best[0], best[1]))
        t += hop
    return out


def lag_at(local, lag, t):
    if len(local) < 2:
        return np.full_like(t, lag, dtype=float)
    ts = np.array([x[0] for x in local])
    ls = np.array([x[1] for x in local])
    # Drop outliers (a window matching a repeated scene elsewhere).
    med = np.median(ls)
    keep = np.abs(ls - med) < 1.5
    if keep.sum() >= 2:
        ts, ls = ts[keep], ls[keep]
    return np.interp(t, ts, ls)


# ---------------------------------------------------------------- measures

def rate_over_time(rec, win=1.0):
    """Pictures per second, in windows of `win` seconds."""
    c = rec.changes()
    k = max(1, int(round(win * rec.fps)))
    n = rec.n // k
    if n == 0:
        return np.zeros(0), np.zeros(0)
    per = c[: n * k].reshape(n, k).sum(axis=1) / win
    return (np.arange(n) + 0.5) * win, per


def aligned_picture_diff(ref, conv, local, lag):
    js = np.arange(conv.n)
    tc = js / conv.fps
    lagt = lag_at(local, lag, tc)
    diff = np.full(conv.n, np.nan)
    ref_idx = np.full(conv.n, -1)
    for j in js:
        i0 = int(round((tc[j] + lagt[j]) * ref.fps))
        best, bi = None, -1
        for i in range(i0 - 3, i0 + 4):        # tolerate a few frames of jitter
            if 0 <= i < ref.n:
                d = float(np.abs(ref.thumbs[i] - conv.thumbs[j]).mean())
                if best is None or d < best:
                    best, bi = d, i
        if best is not None:
            diff[j], ref_idx[j] = best, bi
    return diff, ref_idx


def pick_moments(diff, conv, ref, ref_idx, count=6, sep_s=2.0):
    ok = ~np.isnan(diff)
    if ok.sum() == 0:
        return []
    k = 15
    sm = np.convolve(np.nan_to_num(diff, nan=0.0), np.ones(k) / k, mode="same")
    order = np.argsort(-sm)
    chosen = []
    for j in order:
        if not ok[j] or ref_idx[j] < 0:
            continue
        if sm[j] < 6:                      # under ~6/255 average: alike
            break
        both_dark = conv.thumbs[j].mean() < 8 and ref.thumbs[ref_idx[j]].mean() < 8
        if both_dark:
            continue
        if all(abs(j - c) > sep_s * conv.fps for c in chosen):
            chosen.append(int(j))
        if len(chosen) >= count:
            break
    return sorted(chosen)


def sound_measures(ref, conv, lag):
    """Compares the two sounds over their overlap (ref shifted by lag)."""
    rate = conv.rate
    shift = int(round(lag * rate))
    a = ref.audio[shift:] if shift >= 0 else np.concatenate([np.zeros((-shift, 2), np.float32), ref.audio])
    n = min(len(a), len(conv.audio))
    res = {"overlap_s": n / rate}
    if n < rate:
        return res, None, None
    a, b = a[:n], conv.audio[:n]

    def db(x):
        return 20 * np.log10(np.sqrt((x ** 2).mean() + 1e-12))
    res["level_ref"], res["level_conv"] = db(a), db(b)
    res["balance_ref"] = db(a[:, 0]) - db(a[:, 1])
    res["balance_conv"] = db(b[:, 0]) - db(b[:, 1])
    # Frequency balance: share of energy in bands, from an averaged spectrum.
    def bands(x):
        m = x.mean(axis=1)
        seg = 4096
        k = len(m) // seg
        if k == 0:
            return None
        spec = (np.abs(np.fft.rfft(m[: k * seg].reshape(k, seg) * np.hanning(seg), axis=1)) ** 2).mean(axis=0)
        f = np.fft.rfftfreq(seg, 1 / rate)
        edges = [(20, 250), (250, 2000), (2000, 6000), (6000, 20000)]
        tot = spec[(f >= 20)].sum() + 1e-20
        return [10 * np.log10(spec[(f >= lo) & (f < hi)].sum() / tot + 1e-12) for lo, hi in edges], spec, f
    ba, bb = bands(a), bands(b)
    if ba and bb:
        res["bands_ref"], res["bands_conv"] = ba[0], bb[0]
    # Clicks: single samples that jump away and straight back (a dropped or
    # bad sample), not the steep edges of the music itself.
    def clicks(x):
        m = x.mean(axis=1)
        d1 = m[1:-1] - m[:-2]
        d2 = m[2:] - m[1:-1]
        back = np.abs(m[2:] - m[:-2])
        big = np.minimum(np.abs(d1), np.abs(d2))
        idx = np.nonzero((big > 0.12) & (np.sign(d1) != np.sign(d2)) & (back < 0.3 * big))[0]
        if len(idx) == 0:
            return 0
        return int(1 + (np.diff(idx) > rate // 50).sum())   # bursts within 20 ms count once
    res["clicks_ref"], res["clicks_conv"] = clicks(a), clicks(b)
    # Stretches (>= 0.3 s) where one side is near silent and the other is not.
    ea, eb = envelope(a, rate), envelope(b, rate)
    m = min(len(ea), len(eb))
    missing, extra = [], []
    for name, quiet, loud, out in (("missing", eb, ea, missing), ("extra", ea, eb, extra)):
        flag = (quiet[:m] < -55) & (loud[:m] > -35)
        start = None
        for i, f in enumerate(np.append(flag, False)):
            if f and start is None:
                start = i
            elif not f and start is not None:
                if i - start >= 30:
                    out.append((start / 100.0, i / 100.0))
                start = None
    res["missing"], res["extra"] = missing, extra
    return res, (a, b), (ba, bb)


# ---------------------------------------------------------------- report

def plot_all(out, ref, conv, method, lag, local, diff, snd_pair, rate_ref, rate_conv, moments):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    plt.rcParams.update({"figure.facecolor": "white", "axes.grid": True, "grid.alpha": 0.3, "font.size": 9})
    C_REF, C_CONV = "#888888", "#2f6fdf"
    files = {}

    # Frame rate (converted time axis; reference shifted onto it)
    fig, ax = plt.subplots(figsize=(10, 2.8))
    tr, rr = rate_ref
    tc, rc = rate_conv
    lt = lag_at(local, lag, tc) if len(tc) else tc
    ax.step(tr - np.interp(tr, tc + lt, lt) if len(tc) else tr, rr, where="mid", color=C_REF, label="Emulator (console)")
    ax.step(tc, rc, where="mid", color=C_CONV, label="Converted", alpha=0.85)
    ax.set_xlim(0, conv.duration())
    ax.set_ylim(0, 65)
    ax.set_xlabel("seconds (converted game)")
    ax.set_ylabel("new pictures / s")
    ax.legend(loc="upper right")
    fig.tight_layout()
    files["rate"] = "rate.png"
    fig.savefig(os.path.join(out, files["rate"]), dpi=110)
    plt.close(fig)

    # Speed (lag over time)
    if len(local) >= 2:
        fig, ax = plt.subplots(figsize=(10, 2.4))
        ax.plot([x[0] for x in local], [x[1] for x in local], "o-", color=C_CONV, ms=3)
        ax.set_xlabel("seconds (converted game)")
        ax.set_ylabel("console ahead by (s)")
        fig.tight_layout()
        files["lag"] = "lag.png"
        fig.savefig(os.path.join(out, files["lag"]), dpi=110)
        plt.close(fig)

    # Picture difference over time
    fig, ax = plt.subplots(figsize=(10, 2.4))
    t = np.arange(conv.n) / conv.fps
    ax.plot(t, diff, color=C_CONV, lw=0.8)
    for j in moments:
        ax.axvline(j / conv.fps, color="#e0703a", lw=1, alpha=0.7)
    ax.set_xlim(0, conv.duration())
    ax.set_xlabel("seconds (converted game)")
    ax.set_ylabel("difference (0-255)")
    fig.tight_layout()
    files["diff"] = "diff.png"
    fig.savefig(os.path.join(out, files["diff"]), dpi=110)
    plt.close(fig)

    if snd_pair is not None:
        a, b = snd_pair
        rate = conv.rate
        ea, eb = envelope(a, rate), envelope(b, rate)
        fig, ax = plt.subplots(figsize=(10, 2.6))
        ax.plot(np.arange(len(ea)) / 100, np.maximum(ea, -80), color=C_REF, lw=0.7, label="Emulator")
        ax.plot(np.arange(len(eb)) / 100, np.maximum(eb, -80), color=C_CONV, lw=0.7, label="Converted", alpha=0.85)
        ax.set_xlabel("seconds (converted game)")
        ax.set_ylabel("loudness (dB)")
        ax.set_ylim(-80, 0)
        ax.legend(loc="upper right")
        fig.tight_layout()
        files["loud"] = "loudness.png"
        fig.savefig(os.path.join(out, files["loud"]), dpi=110)
        plt.close(fig)

        secs = min(len(a), len(b)) / rate
        span = min(secs, 60.0)
        fig, axes = plt.subplots(2, 1, figsize=(10, 4.6), sharex=True)
        for ax, x, name in ((axes[0], a, "Emulator"), (axes[1], b, "Converted")):
            m = x[: int(span * rate)].mean(axis=1)
            with np.errstate(divide="ignore"):
                ax.specgram(m + 1e-7, NFFT=1024, Fs=rate, noverlap=512, cmap="magma", vmin=-130, vmax=-20)
            ax.set_ylim(0, 16000)
            ax.set_ylabel(f"{name}\nHz")
            ax.grid(False)
        axes[1].set_xlabel("seconds (converted game)")
        fig.tight_layout()
        files["spec"] = "spectrogram.png"
        fig.savefig(os.path.join(out, files["spec"]), dpi=110)
        plt.close(fig)
    return files


def lag_runs(local, jump=0.5):
    """Splits the windows' lags into runs without jumps (a jump is a loading
    time or a skipped scene that differs, not a difference in speed)."""
    runs, cur = [], []
    for x in local:
        if cur and abs(x[1] - cur[-1][1]) >= jump:
            runs.append(cur)
            cur = []
        cur.append(x)
    if cur:
        runs.append(cur)
    return runs


def drift_speed(local):
    """Console seconds per converted second, measured inside the longest run of
    windows without a jump (Theil-Sen, so one odd window doesn't tilt it).
    None when no run is long enough to tell."""
    best = None
    for run in lag_runs(local):
        ts = np.array([x[0] for x in run])
        ls = np.array([x[1] for x in run])
        if len(ts) < 4 or np.ptp(ts) < 20:
            continue
        slopes = [(ls[j] - ls[i]) / (ts[j] - ts[i]) for i in range(len(ts)) for j in range(i + 1, len(ts))
                  if ts[j] - ts[i] >= 8]
        if slopes and (best is None or np.ptp(ts) > best[1]):
            best = (1.0 + float(np.median(slopes)), float(np.ptp(ts)))
    return best[0] if best else None


def lag_jumps(local, jump=0.5):
    runs = lag_runs(local, jump)
    out = []
    for a, b in zip(runs, runs[1:]):
        out.append(((a[-1][0] + b[0][0]) / 2, float(np.median([x[1] for x in b]) - np.median([x[1] for x in a]))))
    return out


def write_report(out, ref, conv, al, files, rate_ref, rate_conv, diff, moments, pairs, snd, title):
    method, lag, corr, local, alt = al
    e = html.escape

    def avg_rate(r, t0=0.0, t1=None):
        """Average new pictures per second over [t0, t1) of that recording."""
        c = r.changes()
        a = max(0, int(t0 * r.fps))
        b = r.n if t1 is None else min(r.n, int(t1 * r.fps))
        return c[a:b].sum() / max(1e-9, (b - a) / r.fps)
    speed = drift_speed(local)
    good = diff[~np.isnan(diff)]
    alike = float((good < 6).mean() * 100) if len(good) else 0.0

    rows = []
    def row(name, ref_v, conv_v, note=""):
        rows.append(f"<tr><td>{e(name)}</td><td>{ref_v}</td><td>{conv_v}</td><td>{note}</td></tr>")
    row("Recorded", f"{ref.duration():.1f} s ({ref.n} frames at {ref.fps:.2f} Hz)",
        f"{conv.duration():.1f} s ({conv.n} frames at {conv.fps:.0f} Hz)")
    row("New pictures per second (average, same stretch)", f"{avg_rate(ref, lag, lag + conv.duration()):.1f}",
        f"{avg_rate(conv):.1f}")
    if snd:
        if "level_ref" in snd:
            dl = snd["level_conv"] - snd["level_ref"]
            row("Overall loudness", f"{snd['level_ref']:.1f} dB", f"{snd['level_conv']:.1f} dB",
                f"{dl:+.1f} dB" + (" (noticeably different)" if abs(dl) > 3 else ""))
            row("Left/right balance", f"{snd['balance_ref']:+.1f} dB", f"{snd['balance_conv']:+.1f} dB")
        if "bands_ref" in snd:
            names = ["bass <250 Hz", "mids 250-2k", "upper 2k-6k", "treble >6k"]
            ref_b = " · ".join(f"{v:.0f}" for v in snd["bands_ref"])
            conv_b = " · ".join(f"{v:.0f}" for v in snd["bands_conv"])
            worst = max(range(4), key=lambda k: abs(snd["bands_conv"][k] - snd["bands_ref"][k]))
            dd = snd["bands_conv"][worst] - snd["bands_ref"][worst]
            row("Frequency balance (dB share: bass · mids · upper · treble)", ref_b, conv_b,
                f"biggest difference: {names[worst]} {dd:+.1f} dB")
        if "clicks_ref" in snd:
            row("Clicks", str(snd["clicks_ref"]), str(snd["clicks_conv"]))
        if snd.get("missing") or snd.get("extra"):
            fmt = lambda xs: ", ".join(f"{a:.1f}-{b:.1f} s" for a, b in xs[:8]) + (" …" if len(xs) > 8 else "")
            row("Sound only in the emulator", "", fmt(snd["missing"]) or "none", "converted is silent there")
            row("Sound only in the converted game", "", fmt(snd["extra"]) or "none", "emulator is silent there")

    verdict = []
    verdict.append(f"Lined up by <b>{method}</b>: the console is {lag:+.2f} s ahead "
                   f"(its boot screen and loading take that long; match score {corr:.2f}).")
    if speed is not None:
        pct = speed * 100
        if abs(pct - 100) < 1.5:
            verdict.append(f"Speed: the converted game runs at the console's speed ({pct:.1f}%).")
        else:
            verdict.append(f"Speed: the converted game runs at <b>{pct:.1f}%</b> of the console's speed "
                           f"({'faster' if pct > 100 else 'slower'}), measured over a stretch without jumps.")
    else:
        verdict.append("Speed: no long enough stretch without jumps to measure (record longer for that).")
    for t, d in lag_jumps(local):
        verdict.append(f"Around {t:.0f} s the converted game gets {abs(d):.1f} s {'ahead' if d > 0 else 'behind'} "
                       f"(a loading time or a skipped scene that differs).")
    verdict.append(f"Picture: {alike:.0f}% of frames look alike (average difference under 6 of 255).")

    snaps_html = []
    for (j, i, cfile, rfile, d) in pairs:
        snaps_html.append(
            f"<div class='pair'><div class='cap'>converted {j / conv.fps:.1f} s (frame {j}) · emulator frame {i} · "
            f"difference {d:.0f}</div><img src='{rfile}'><img src='{cfile}'></div>")

    def img(k, alt_text):
        return f"<img class='plot' src='{files[k]}' alt='{alt_text}'>" if k in files else ""

    doc = f"""<!DOCTYPE html><html><head><meta charset="utf-8"><title>{e(title)}</title>
<style>
body{{font-family:Segoe UI,system-ui,sans-serif;margin:24px auto;max-width:1100px;color:#1d2330;padding:0 16px}}
h1{{font-size:22px;margin-bottom:4px}} h2{{font-size:16px;margin-top:28px;border-bottom:1px solid #dde2ea;padding-bottom:4px}}
table{{border-collapse:collapse;width:100%;font-size:13px}} td,th{{border-bottom:1px solid #e8ebf0;padding:6px 8px;text-align:left;vertical-align:top}}
th{{background:#f4f6f9}} .plot{{width:100%;margin:6px 0}} .pair{{display:inline-block;margin:6px 10px 12px 0}}
.pair img{{width:320px;image-rendering:pixelated;border:1px solid #ccd;margin-right:4px}} .cap{{font-size:12px;color:#556}}
.muted{{color:#667;font-size:13px}} ul{{line-height:1.6}}
</style></head><body>
<h1>{e(title)}</h1>
<div class="muted">Emulator: Opera ({e(ref.info.get('bios', 'BIOS'))}) · Converted: 3DO to PC · times are the converted game's</div>
<h2>Summary</h2><ul>{''.join(f'<li>{v}</li>' for v in verdict)}</ul>
<table><tr><th></th><th>Emulator (console)</th><th>Converted</th><th></th></tr>{''.join(rows)}</table>
<h2>Frame rate</h2><p class="muted">How many times a second each draws a new picture (3DO games often run at 20 or 30).</p>
{img('rate', 'frame rate')}
<h2>Speed</h2><p class="muted">How far the console is ahead at each point. A flat line means the same speed; a slope means one runs faster.</p>
{img('lag', 'speed')}
<h2>Picture</h2><p class="muted">Difference between matching frames (thumbnails, 0 = identical). Orange lines: the moments shown below, emulator left, converted right.</p>
{img('diff', 'picture difference')}
{''.join(snaps_html) or '<p class="muted">No moments stood out.</p>'}
<h2>Sound</h2>{img('loud', 'loudness')}{img('spec', 'spectrogram')}
</body></html>"""
    with open(os.path.join(out, "report.html"), "w", encoding="utf-8") as f:
        f.write(doc)


def bmp_to_png(src, dst):
    from PIL import Image
    Image.open(src).convert("RGB").save(dst)


def analyze(ref_dir, conv_dir, out, title="Comparison", snapper=None):
    os.makedirs(out, exist_ok=True)
    ref, conv = Rec(ref_dir), Rec(conv_dir)
    al = align(ref, conv)
    method, lag, corr, local, alt = al
    diff, ref_idx = aligned_picture_diff(ref, conv, local, lag)
    moments = pick_moments(diff, conv, ref, ref_idx)
    pairs = []
    if moments and snapper is not None:
        snapper([int(ref_idx[j]) for j in moments], moments)
    for j in moments:
        i = int(ref_idx[j])
        rs, cs = os.path.join(ref_dir, "snaps", f"snap_{i}.bmp"), os.path.join(conv_dir, "snaps", f"snap_{j + 1}.bmp")
        if os.path.exists(rs) and os.path.exists(cs):
            rf, cf = f"emu_{i}.png", f"conv_{j}.png"
            bmp_to_png(rs, os.path.join(out, rf))
            bmp_to_png(cs, os.path.join(out, cf))
            pairs.append((j, i, cf, rf, float(diff[j])))
    snd, snd_pair, _ = sound_measures(ref, conv, lag)
    rate_ref, rate_conv = rate_over_time(ref), rate_over_time(conv)
    files = plot_all(out, ref, conv, method, lag, local, diff, snd_pair, rate_ref, rate_conv, moments)
    write_report(out, ref, conv, al, files, rate_ref, rate_conv, diff, moments, pairs, snd, title)
    print(f"aligned by {method}: console ahead {lag:+.2f} s (score {corr:.2f}; sound {alt[0]:+.2f}/{alt[1]:.2f}, "
          f"picture {alt[2]:+.2f}/{alt[3]:.2f}); {len(local)} windows; report: {os.path.join(out, 'report.html')}")
    return al


# ---------------------------------------------------------------- running both

def run_converted(exe, rec, frames, press=None, snaps=None):
    os.makedirs(rec, exist_ok=True)
    env = dict(os.environ, TDORT_FRAMES=str(frames), TDORT_RECORD=os.path.abspath(rec))
    env.pop("TDORT_WAV", None)
    if press:
        env["TDORT_PRESS"] = press
    if snaps:
        env["TDORT_SNAP"] = ",".join(str(s) for s in snaps)
    with open(os.path.join(rec, "run.log"), "w") as log:
        subprocess.run([os.path.abspath(exe), "--headless"], cwd=os.path.dirname(os.path.abspath(exe)),
                       env=env, stdout=log, stderr=subprocess.STDOUT, check=False)


def shift_press(press, local, lag, fps_ref=59.94):
    """The same buttons on the console's timeline: each press moved by the lag
    measured at that moment of the game (the console's boot and loading)."""
    out = []
    for item in filter(None, press.split(",")):
        rng, _, btn = item.partition(":")
        a_, _, b_ = rng.partition("-")
        a0 = int(a_)
        b0 = int(b_) if b_ else a0
        la = float(lag_at(local, lag, np.array([a0 / 60.0]))[0])
        ra = int(round((a0 / 60.0 + la) * fps_ref))
        out.append(f"{ra}-{ra + (b0 - a0)}:{btn}")
    return ",".join(out)


def run_emulator(a, rec, frames, press=None, offset=0, snaps=None):
    cmd = [a.runner, a.core, a.disc, rec, "--system", a.system, "--frames", str(frames),
           "--opt", "opera_dsp_threaded=disabled", "--opt", f"opera_bios={a.bios}", "--offset", str(offset)]
    if press:
        cmd += ["--press", press]
    if snaps:
        cmd += ["--snap", ",".join(str(s) for s in snaps)]
    with open(os.path.join(rec, "run.log") if os.path.isdir(rec) else os.devnull, "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    with open(os.path.join(rec, "info.txt"), "a") as f:
        f.write(f"bios\t{a.bios}\n")


def cmd_run(a):
    out = a.out
    ref_dir, conv_dir = os.path.join(out, "emulator"), os.path.join(out, "converted")
    for d in (ref_dir, conv_dir):
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
    title = a.title or os.path.splitext(os.path.basename(a.disc))[0]
    boot_margin = int(40 * 60)            # the console's boot and logo time, generously
    offset = 0
    ref_press = a.press
    if a.press:
        # First a run without buttons to learn how far ahead the console is, so
        # the emulator gets each button at the same moment of the game.
        print("measuring the console's head start…")
        probe = min(a.frames, 1800)
        run_converted(a.game, conv_dir, probe)
        run_emulator(a, ref_dir, probe + boot_margin)
        al = analyze(ref_dir, conv_dir, os.path.join(out, "probe"), title)
        ref_press = shift_press(a.press, al[3], al[1])
        print("console buttons:", ref_press)
        for d in (ref_dir, conv_dir):
            shutil.rmtree(d, ignore_errors=True)
            os.makedirs(d)
    print("recording the converted game…")
    run_converted(a.game, conv_dir, a.frames, a.press)
    print("recording the emulator…")
    run_emulator(a, ref_dir, a.frames + boot_margin, ref_press, offset)
    if a.press:
        # The console's head start changes as the game goes on (its loading
        # times differ), so the presses are placed again from this run's own
        # measurements, and the console recorded once more.
        al = analyze(ref_dir, conv_dir, os.path.join(out, "pass1"), title)
        new_press = shift_press(a.press, al[3], al[1])
        if new_press != ref_press:
            ref_press = new_press
            print("console buttons, corrected:", ref_press)
            shutil.rmtree(ref_dir, ignore_errors=True)
            os.makedirs(ref_dir)
            run_emulator(a, ref_dir, a.frames + boot_margin, ref_press, offset)

    def snapper(ref_frames, conv_frames):
        # Separate runs into snaps\ so the recordings themselves stay whole.
        print("taking pictures of the moments that differ most…")
        for d in (ref_dir, conv_dir):
            os.makedirs(os.path.join(d, "snaps"), exist_ok=True)
        run_converted(a.game, os.path.join(conv_dir, "snaps"), max(conv_frames) + 2, a.press, [j + 1 for j in conv_frames])
        run_emulator(a, os.path.join(ref_dir, "snaps"), max(ref_frames) + 2, ref_press, offset, ref_frames)
    analyze(ref_dir, conv_dir, out, title, snapper)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("--game", required=True, help="the converted game's executable")
    r.add_argument("--disc", required=True, help="the disc image (.iso, .cue, .chd)")
    r.add_argument("--frames", type=int, default=1800)
    r.add_argument("--press", default="", help="buttons as for TDORT_PRESS")
    r.add_argument("--core", default=os.environ.get("OPERA_CORE", "opera_libretro.so"))
    r.add_argument("--runner", default=os.environ.get("REF_RUNNER", os.path.join(HERE, "ref_runner")))
    r.add_argument("--system", default=os.environ.get("OPERA_SYSTEM", "."), help="folder with the BIOS")
    r.add_argument("--bios", default="panafz1.bin")
    r.add_argument("--title", default="")
    r.add_argument("--out", required=True)
    an = sub.add_parser("analyze")
    an.add_argument("emulator")
    an.add_argument("converted")
    an.add_argument("out")
    an.add_argument("--title", default="Comparison")
    a = p.parse_args()
    if a.cmd == "run":
        cmd_run(a)
    else:
        analyze(a.emulator, a.converted, a.out, a.title)


if __name__ == "__main__":
    main()

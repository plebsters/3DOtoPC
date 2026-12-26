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
  compare.py video --game <converted exe> --disc <image> --press @presses.txt --frames 4800
                   [--layout 1x|4x|both|pc-1x|pc-4x|pc-both] [--clip 20-50] --out <dir>
                   (pc-*: 3DO to PC on its own, no console; --disc is then optional)
  compare.py analyze <emulator dir> <converted dir> <report dir>
"""
import argparse
import json
import math
import re
import html
import os
import shutil
import subprocess
import sys
import tempfile
import wave

import numpy as np

# Frame rates of the two sides. A PAL game (display=pal in its game.cfg) runs
# at 50 frames a second, and the console is then run in PAL mode too; taken as
# 60, Syndicate's PAL demo looked 20% fast beside the console's 60 Hz run.
# Set by use_game(); COMPARE_OLD_PAL=1: both sides at 60, as before.
CONV_FPS = 60.0
REF_FPS = 59.94
PAL_MODE = "pal1"


def game_is_pal(exe):
    if os.environ.get("COMPARE_OLD_PAL"):
        return False
    if os.environ.get("TDORT_PAL"):
        return os.environ["TDORT_PAL"] not in ("", "0")
    try:
        with open(os.path.join(os.path.dirname(os.path.abspath(exe)), "game.cfg")) as f:
            return any(l.strip() == "display=pal" for l in f)
    except OSError:
        return False


def use_game(exe):
    global CONV_FPS, REF_FPS
    pal = game_is_pal(exe)
    CONV_FPS, REF_FPS = (50.0, 50.0) if pal else (60.0, 59.94)
    return pal

TW, TH = 40, 30
HERE = os.path.dirname(os.path.abspath(__file__))


def progress(pct, msg=None):
    """A line for people, then "PROGRESS <percent>" for the 3DO to PC window's bar."""
    if msg:
        print(msg, flush=True)
    print(f"PROGRESS {int(pct)}", flush=True)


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
    # A tune that repeats can match at the wrong time (Nishimura Kyoutarou
    # Travel Mystery: 11 s out at 0.57, which put the presses in the wrong
    # scenes). When the two disagree, the pictures themselves decide.
    if method == "sound" and abs(lag_a - lag_p) > 100:
        lag2 = refine_picture(ref, conv, lag_p / 100.0)
        d1, d2 = picture_distance(ref, conv, lag, step=4), picture_distance(ref, conv, lag2, step=4)
        if d1 is not None and d2 is not None and d2 < 0.7 * d1:
            method, lag, corr = "picture", lag2, corr_p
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


CLOSE = 12.0      # thumbnail difference (0-255 mean) below which two frames count as matching


def write_summary(out, conv, al, diff, ref_idx, skip_s=10.0):
    """summary.json: a few numbers for batch tests (tools/batch-test.ps1 -Opera).
    The first seconds are left out: the console shows its own logo while it boots."""
    method, lag, corr = al[0], al[1], al[2]
    j0 = min(int(skip_s * conv.fps), max(0, conv.n - 1))
    d = diff[j0:]
    ok = ~np.isnan(d)
    res = {"aligned_by": method, "console_ahead_s": round(float(lag), 3), "align_score": round(float(corr), 3),
           "frames_compared": int(ok.sum())}
    if ok.sum():
        dv = d[ok]
        worst = int(np.nanargmax(d)) + j0
        res.update({"mean_diff": round(float(dv.mean()), 2), "median_diff": round(float(np.median(dv)), 2),
                    "matching_pct": round(100.0 * float((dv < CLOSE).mean()), 1),
                    "worst_frame": worst + 1, "worst_console_frame": int(ref_idx[worst]) + 1,
                    "worst_diff": round(float(diff[worst]), 2)})
    with open(os.path.join(out, "summary.json"), "w") as f:
        json.dump(res, f, indent=1)
    return res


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
    write_summary(out, conv, al, diff, ref_idx)
    print(f"aligned by {method}: console ahead {lag:+.2f} s (score {corr:.2f}; sound {alt[0]:+.2f}/{alt[1]:.2f}, "
          f"picture {alt[2]:+.2f}/{alt[3]:.2f}); {len(local)} windows; report: {os.path.join(out, 'report.html')}")
    return al


# ---------------------------------------------------------------- running both

class SavesAside:
    """The converted game's own saves (its nvram folder) are moved aside while the tool
    runs it, so every run starts from the same state, and put back after."""
    def __init__(self, exe):
        self.dir = os.path.join(os.path.dirname(os.path.abspath(exe)), "nvram")
        self.backup = self.dir + ".compare-backup"

    def __enter__(self):
        if os.path.isdir(self.dir) and not os.path.exists(self.backup):
            os.rename(self.dir, self.backup)
        return self

    def reset(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def __exit__(self, *exc):
        self.reset()
        if os.path.isdir(self.backup):
            os.rename(self.backup, self.dir)


def press_arg(press):
    """The presses as they are, or "@file" for a long list: Windows limits an
    environment variable or a command line to 32 KB, and a recording of a long
    session can be bigger."""
    if len(press) <= 4000:
        return press
    import tempfile
    fd, path = tempfile.mkstemp(prefix="tdort_press_", suffix=".txt")
    with os.fdopen(fd, "w") as f:
        f.write(press.replace(",", "\n"))
    return "@" + path


def converted_env(rec, frames, press=None, snaps=None, scale=None, video=False):
    # Smoothing off unless --smooth (cmd_video sets it): the converted game is
    # shown as it draws, unblended, next to the console.
    env = dict(os.environ, TDORT_FRAMES=str(frames))
    env.setdefault("TDORT_SMOOTH", "0")
    env.setdefault("TDORT_HD", "0")       # HD textures off unless --hd (cmd_video sets it)
    for k in ("TDORT_WAV", "TDORT_RECORD", "TDORT_RECORD_VIDEO", "TDORT_PRESS", "TDORT_SNAP", "TDORT_SCALE"):
        env.pop(k, None)
    if rec:
        env["TDORT_RECORD"] = os.path.abspath(rec)
    if press:
        env["TDORT_PRESS"] = press_arg(press)
    if snaps:
        env["TDORT_SNAP"] = ",".join(str(s) for s in snaps)
    if scale:
        env["TDORT_SCALE"] = str(scale)
    if video:
        env["TDORT_RECORD_VIDEO"] = "-"
    return env


def run_converted(exe, rec, frames, press=None, snaps=None):
    os.makedirs(rec, exist_ok=True)
    shutil.rmtree(os.path.join(os.path.dirname(os.path.abspath(exe)), "nvram"), ignore_errors=True)
    with open(os.path.join(rec, "run.log"), "w") as log:
        subprocess.run([os.path.abspath(exe), "--headless"], cwd=os.path.dirname(os.path.abspath(exe)),
                       env=converted_env(rec, frames, press, snaps), stdout=log, stderr=subprocess.STDOUT, check=False)
    check_recorded(exe, rec)


def check_recorded(exe, rec):
    """Stops with a plain explanation when the converted game recorded nothing."""
    if os.path.exists(os.path.join(rec, "info.txt")):
        return
    try:
        with open(os.path.join(rec, "run.log"), encoding="utf-8", errors="replace") as f:
            tail = f.read().splitlines()[-15:]
    except OSError:
        tail = []
    name = os.path.basename(exe)
    if not os.path.exists(os.path.join(rec, "frames.tsv")):
        why = (f"{name} didn't record anything. It was most likely converted with an older 3DO to PC, "
               "before games could record themselves. Convert it again with this build, then run this again.")
    else:
        why = f"{name} stopped before the end of the recording (it may have crashed); see its messages below."
    sys.exit("\n" + why + ("\n\nLast messages from the game:\n  " + "\n  ".join(tail) if tail else "") + "\n")


def scene_cuts(rec):
    """Frames where the picture changes completely (a new screen, the end of a
    loading screen): big jumps in the thumbnail, or dark to lit."""
    g = rec.gray
    d = np.zeros(rec.n)
    d[1:] = np.abs(g[1:] - g[:-1]).mean(axis=1)
    lum = g.mean(axis=1)
    lit = np.zeros(rec.n, bool)
    lit[1:] = (lum[:-1] < 8) & (lum[1:] >= 16)
    cuts = np.nonzero((d > 28) | lit)[0]
    out = []
    for c in cuts:                         # one cut per change
        if not out or c - out[-1] > 30:
            out.append(int(c))
    # A cut to a dark screen matches any other dark screen: not an anchor.
    return [c for c in out if lum[min(rec.n - 1, c + 10)] >= 10]


def match_scene(conv, ref, j0, predicted_i, before_s=3.0, after_s=30.0, length=40):
    """The console frame where the screen that starts at converted frame j0
    starts too, searched around predicted_i. None when nothing matches well.
    Looks up to 30 s ahead: Captain Quazar's console takes about 12 s longer
    to load a level. When the first 40 frames differ (the two games already
    play differently right after the change), the first 12 frames decide,
    if they match clearly better there than anywhere else."""
    seq = conv.thumbs[j0:j0 + length]
    if len(seq) < 10:
        return None
    lo = max(0, int(predicted_i - before_s * ref.fps))
    hi = min(ref.n - len(seq), int(predicted_i + after_s * ref.fps))
    if hi <= lo:
        return None
    best = (None, None)
    for i in range(lo, hi):
        dist = float(np.abs(ref.thumbs[i:i + len(seq)] - seq).mean())
        if best[0] is None or dist < best[0]:
            best = (dist, i)
    if best[0] is not None and best[0] <= 16:
        return best[1]
    short = conv.thumbs[j0:j0 + 12]
    d = np.array([float(np.abs(ref.thumbs[i:i + len(short)] - short).mean()) for i in range(lo, hi)])
    k = int(np.argmin(d))
    far = np.abs(np.arange(len(d)) - k) > ref.fps / 2
    if d[k] <= 10 and (not far.any() or d[k] < 0.6 * d[far].min()):
        return lo + k
    return None


def first_picture_lag(ref, conv, length_s=3.0, max_s=30.0, pre=30):
    """The console's head start from the game's first picture: the converted
    game's first lit frames (with the half second of black before them, which
    pins down the moment the picture appears) found in the console's run, past
    its BIOS logo. Returns (lag_s, distance, best distance elsewhere) or None.
    Captain Quazar opens on a dim, slow starfield; matching by sound put the
    console 5.2 s behind instead of 8.3, its first buttons landed while it was
    still booting, and nothing afterwards lined up."""
    lum = conv.gray.mean(axis=1)
    lit = np.nonzero(lum >= 3)[0]
    if not len(lit):
        return None
    j0 = int(lit[0])
    js = max(0, j0 - pre)
    n = int(length_s * conv.fps) + (j0 - js)
    seq = conv.thumbs[js:js + n]
    if len(seq) < n:
        return None
    idx = np.round(np.arange(n) * ref.fps / conv.fps).astype(int)
    hi = min(ref.n - idx[-1] - 1, int(max_s * ref.fps))
    if hi <= 0:
        return None
    dists = np.array([float(np.abs(ref.thumbs[i + idx] - seq).mean()) for i in range(hi)])
    i0 = int(np.argmin(dists))
    far = np.abs(np.arange(hi) - i0) > ref.fps / 2
    other = float(dists[far].min()) if far.any() else None
    return i0 / ref.fps - js / conv.fps, float(dists[i0]), other


def press_items(press):
    out = []
    for item in filter(None, press.split(",")):
        rng, _, btn = item.partition(":")
        a_, _, b_ = rng.partition("-")
        a0 = int(a_)
        out.append((a0, int(b_) if b_ else a0, btn))
    return out


def anchor_of(frame, cuts):
    prior = [c for c in cuts if c <= frame and frame - c < 60 * CONV_FPS]
    return prior[-1] if prior else None


def place_frame(frame, conv, ref, local, lag, cuts, cache, fps_ref=None):
    """Where converted frame `frame` falls on the console: after the same screen
    change (anchor) if the console reached it, else by the measured lag."""
    fps_ref = fps_ref or REF_FPS
    cf = conv.fps if conv is not None else CONV_FPS
    j0 = anchor_of(frame, cuts)
    if j0 is not None:
        if j0 not in cache:
            pred = (j0 / cf + float(lag_at(local, lag, np.array([j0 / cf]))[0])) * ref.fps
            cache[j0] = match_scene(conv, ref, j0, pred)
        if cache[j0] is not None:
            return int(round(cache[j0] * fps_ref / ref.fps + (frame - j0) * fps_ref / cf)), j0
    t = frame / cf
    return int(round((t + float(lag_at(local, lag, np.array([t]))[0])) * fps_ref)), None


def shift_press(press, local, lag, conv=None, ref=None, fps_ref=None):
    """All presses at once, by anchors where they match, else by the lag (used
    for a quick estimate; record_pair places them screen by screen)."""
    fps_ref = fps_ref or REF_FPS
    cf = CONV_FPS
    cuts = scene_cuts(conv) if conv is not None and ref is not None else []
    cache, out = {}, []
    for a0, b0, btn in press_items(press):
        ra, anc_a = place_frame(a0, conv, ref, local, lag, cuts, cache, fps_ref) if cuts else \
            (int(round((a0 / cf + float(lag_at(local, lag, np.array([a0 / cf]))[0])) * fps_ref)), None)
        rb, anc_b = place_frame(b0, conv, ref, local, lag, cuts, cache, fps_ref) if cuts else \
            (int(round((b0 / cf + float(lag_at(local, lag, np.array([b0 / cf]))[0])) * fps_ref)), None)
        if b0 - a0 < 60 or rb < ra or anc_a == anc_b:
            rb = ra + int(round((b0 - a0) * fps_ref / cf))
        out.append(f"{ra}-{rb}:{btn}")
    return ",".join(out)


def run_emulator(a, rec, frames, press=None, offset=0, snaps=None):
    cmd = [a.runner, a.core, a.disc, rec, "--system", a.system, "--frames", str(frames),
           "--opt", "opera_dsp_threaded=disabled", "--opt", f"opera_bios={a.bios}", *emu_opts(a), "--offset", str(offset)]
    if press:
        cmd += ["--press", press_arg(press)]
    if snaps:
        cmd += ["--snap", ",".join(str(s) for s in snaps)]
    with open(os.path.join(rec, "run.log") if os.path.isdir(rec) else os.devnull, "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    with open(os.path.join(rec, "info.txt"), "a") as f:
        f.write(f"bios\t{a.bios}{(' + ' + font_opts(a)[1].split('=', 1)[1]) if font_opts(a) else ''}\n")


BUTTONS = "UDLRABCPXlr"


def runner_has_control(a):
    """Whether this ref_runner can be driven press by press (--control)."""
    try:
        r = subprocess.run([a.runner], capture_output=True, text=True, timeout=30)
        return "--control" in (r.stdout + r.stderr)
    except (OSError, subprocess.SubprocessError):
        return False


def mask_events(items):
    """(frame, buttons held from then on) at every change of the held buttons."""
    ends = sorted({a0 for a0, _, _ in items} | {b0 + 1 for _, b0, _ in items})
    out, prev = [], 0
    for f in ends:
        m = 0
        for a0, b0, btn in items:
            if a0 <= f <= b0:
                for ch in btn:
                    k = BUTTONS.find(ch)
                    if k >= 0:
                        m |= 1 << k
        if m != prev:
            out.append((f, m))
            prev = m
    return out


def events_press(events, last_frame):
    """Console press spec from (frame, mask) changes."""
    out = []
    for i, (k, m) in enumerate(events):
        if not m:
            continue
        end = events[i + 1][0] - 1 if i + 1 < len(events) else last_frame
        if end < k:
            end = k
        out.append(f"{k}-{end}:" + "".join(ch for j, ch in enumerate(BUTTONS) if m & (1 << j)))
    return ",".join(out)


def place_live(a, conv, items, lag, ref_dir, emu_frames, fps_ref=None, win=90, length=24):
    """Records the console with each press and release placed where its
    picture matches the converted game's at that moment, not just at the same
    time: ref_runner --control runs ahead to see the next stretch, goes back
    (a saved state) and presses at the best match. A game that loads or turns
    a little faster on one side then still gets each button at the same point
    of play. Escape from Monster Manor: by time alone, the console's walk
    started 3.8 s later in the level and ended in another room.
    Where the converted game's picture is still (nothing to match), the
    press goes by the measured delay. Returns (console presses, delay)."""
    cmd = [a.runner, a.core, a.disc, ref_dir, "--system", a.system, "--frames", str(emu_frames),
           "--opt", "opera_dsp_threaded=disabled", "--opt", f"opera_bios={a.bios}", *emu_opts(a), "--control"]
    log = open(os.path.join(ref_dir, "run.log"), "w")
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True)

    def send(c):
        proc.stdin.write(c + "\n")
        proc.stdin.flush()
        r = proc.stdout.readline().strip()
        if not r or r == "error":
            raise RuntimeError(f"ref_runner --control: {c!r} -> {r!r}")
        return r

    def thumbs():
        raw = np.fromfile(os.path.join(ref_dir, "thumbs.bin"), dtype=np.uint8)
        n = len(raw) // (TW * TH * 3)
        return raw[: n * TW * TH * 3].reshape(n, TH, TW, 3).astype(np.float32)

    fps_ref = fps_ref or REF_FPS
    cf = conv.fps
    events = mask_events(items)
    placed, cur, mask, anchored = [], 0, 0, 0
    try:
        prev_f = None
        for i, (f, m) in enumerate(events):
            progress(15 + 50 * i / max(1, len(events)))
            # A short tap is let go after the same time on the console: the
            # picture can't say when (a menu changes on the press, not on the
            # release). Placed by picture, Slayer's 6-frame menu taps became
            # 1 to 74 frames long on the console, so some were missed and
            # some repeated, and its menu went another way.
            # COMPARE_OLD_TAPS=1: releases are placed like presses.
            if (prev_f is not None and mask and (m & ~mask) == 0 and m != mask and f - prev_f <= 30
                    and not os.environ.get("COMPARE_OLD_TAPS")):
                k = max(cur + 1, cur + int(round((f - prev_f) * fps_ref / cf)))
                send(f"run {k} {mask}")
                cur, mask, prev_f = k, m, f
                placed.append((k, m))
                if os.environ.get("COMPARE_VERBOSE"):
                    print(f"  frame {f}: console frame {k} (same length as the press, delay {lag:.2f} s)")
                continue
            k0 = int(round((f / cf + lag) * fps_ref))
            lo = max(cur, k0 - win)
            hi = min(emu_frames - 1, max(lo + 1, k0 + win))
            send(f"run {lo} {mask}")
            send("save")
            send(f"run {hi} {mask}")
            seq = conv.thumbs[max(0, f - length + 1): f + 1]
            k = k0 if k0 >= lo else lo
            how = "by the delay"
            if len(seq) == length:
                moving = float(np.abs(np.diff(seq, axis=0)).mean())
                t = thumbs()
                ks = list(range(max(lo, length - 1), min(hi, len(t) - 1) + 1))
                if moving >= 0.8 and len(ks) > 5:
                    d = np.array([float(np.abs(t[j - length + 1: j + 1] - seq).mean()) for j in ks])
                    j = int(np.argmin(d))
                    if d[j] <= 18 and d[j] < 0.7 * float(np.median(d)):
                        k, how = ks[j], "by the picture"
                        anchored += 1
                        lag = 0.7 * lag + 0.3 * (k / fps_ref - f / cf)
                elif len(ks) > 5:
                    # A still picture (stopped at a wall, a menu): press once
                    # the console shows it too, not before (it may still be
                    # walking there), but no sooner than the delay says.
                    still = seq[-6:].mean(axis=0)
                    ok = [j for j in ks if j >= k0 and float(np.abs(t[j - 5: j + 1].mean(axis=0) - still).mean()) <= 10]
                    if ok:
                        k, how = ok[0], "once the console shows the same still picture"
                        anchored += 1
            send("load")
            send(f"run {k} {mask}")
            cur, mask, prev_f = k, m, f
            placed.append((k, m))
            if os.environ.get("COMPARE_VERBOSE"):
                print(f"  frame {f}: console frame {k} ({how}, delay {lag:.2f} s)")
        send(f"run {emu_frames} {mask}")
        proc.stdin.write("end\n")
        proc.stdin.flush()
    finally:
        try:
            proc.stdin.close()
        except OSError:
            pass
        proc.wait()
        log.close()
    with open(os.path.join(ref_dir, "info.txt"), "a") as fh:
        fh.write(f"bios\t{a.bios}{(' + ' + font_opts(a)[1].split('=', 1)[1]) if font_opts(a) else ''}\n")
    print(f"  {anchored} of {len(events)} button changes placed by the picture, the rest by the delay")
    return events_press(placed, emu_frames - 1), lag


def record_pair(a):
    """Records the converted game and the emulator with the same buttons.
    The converted game is recorded once with all of them. The console's
    buttons are placed screen by screen: a group of presses goes after the
    same screen change as in the converted game, found in a console run that
    already has the earlier presses (so it really reached that screen); then
    the console is run again with that group added, and so on.
    Returns (emulator dir, converted dir, console presses, title)."""
    out = a.out
    ref_dir, conv_dir = os.path.join(out, "emulator"), os.path.join(out, "converted")
    for d in (ref_dir, conv_dir):
        shutil.rmtree(d, ignore_errors=True)
        os.makedirs(d)
    title = a.title or os.path.splitext(os.path.basename(getattr(a, "disc_name", "") or a.disc))[0]
    boot_margin = int(40 * 60)            # the console's boot and logo time, generously
    progress(3, "recording the converted game...")
    run_converted(a.game, conv_dir, a.frames, a.press)
    global PAL_MODE
    try:
        PAL_MODE = "pal2" if int(Rec(conv_dir).info.get("display_width", 320)) >= 384 else "pal1"
    except (OSError, ValueError):
        PAL_MODE = "pal1"
    emu_frames = a.frames + boot_margin
    if not a.press:
        progress(20, "recording the emulator...")
        run_emulator(a, ref_dir, emu_frames)
        return ref_dir, conv_dir, "", title
    conv = Rec(conv_dir)
    cuts = scene_cuts(conv)
    items = press_items(a.press)
    groups = []                            # consecutive presses that follow the same screen change
    for it in items:
        anc = anchor_of(it[0], cuts)
        if groups and groups[-1][0] == anc:
            groups[-1][1].append(it)
        else:
            groups.append((anc, [it]))
    placed = []
    progress(12, f"placing the console's buttons in {len(groups)} step(s)...")
    # The console's head start, from both sides running without buttons (the
    # same boot, logos and title on both): the starting estimate.
    probe_dir = os.path.join(out, "probe_converted")
    run_converted(a.game, probe_dir, min(a.frames, 1800))
    run_emulator(a, ref_dir, emu_frames)   # no buttons yet
    base = align(Rec(ref_dir), Rec(probe_dir))
    current_lag = base[1]
    fp = first_picture_lag(Rec(ref_dir), Rec(probe_dir))
    if fp and fp[2] is not None and fp[1] < 0.5 * fp[2] and abs(fp[0] - current_lag) > 0.25:
        print(f"  console head start: {fp[0]:.2f} s from the game's first picture "
              f"(by {base[0]} it looked like {current_lag:.2f} s)")
        current_lag = fp[0]
    else:
        print(f"  console head start without buttons: {current_lag:.2f} s")
    if not getattr(a, "by_screen", False) and runner_has_control(a):
        shutil.rmtree(ref_dir, ignore_errors=True)
        os.makedirs(ref_dir)
        ref_press, current_lag = place_live(a, conv, items, current_lag, ref_dir, emu_frames)
        print("console buttons:", ref_press)
        a.last_lag = current_lag
        return ref_dir, conv_dir, ref_press, title
    for g, (anc, group) in enumerate(groups):
        progress(15 + 50 * g / max(1, len(groups)))
        ref = Rec(ref_dir)
        cache = {}
        for a0, b0, btn in group:
            ra, anc_a = place_frame(a0, conv, ref, [], current_lag, cuts, cache)
            rb, anc_b = place_frame(b0, conv, ref, [], current_lag, cuts, cache)
            if b0 - a0 < 60 or rb < ra or anc_a == anc_b:
                rb = ra + int(round((b0 - a0) * REF_FPS / CONV_FPS))
            placed.append(f"{ra}-{rb}:{btn}")
        matched = anc is not None and cache.get(anc) is not None
        if matched:                        # carry this screen's delay forward
            current_lag = cache[anc] / ref.fps - anc / conv.fps
        how = f"after the matching screen, console {current_lag:.2f} s later" if matched else "by the measured delay"
        print(f"  step {g + 1}: {', '.join(placed[-len(group):])} ({how})")
        shutil.rmtree(ref_dir, ignore_errors=True)
        os.makedirs(ref_dir)
        run_emulator(a, ref_dir, emu_frames, ",".join(placed))
    ref_press = ",".join(placed)
    print("console buttons:", ref_press)
    a.last_lag = current_lag               # the delay at the last matched screen (for the video)
    return ref_dir, conv_dir, ref_press, title


def cmd_run(a):
    pal = use_game(a.game)
    a.bios = choose_bios(a, pal)
    if pal:
        print("a PAL game: the console runs in PAL mode (50 Hz)")
    if a.bios != "panafz1.bin":
        print(f"BIOS: {a.bios}")
    with SavesAside(a.game):
        ref_dir, conv_dir, ref_press, title = record_pair(a)

        def snapper(ref_frames, conv_frames):
            # Separate runs into snaps\ so the recordings themselves stay whole.
            print("taking pictures of the moments that differ most...")
            for d in (ref_dir, conv_dir):
                os.makedirs(os.path.join(d, "snaps"), exist_ok=True)
            run_converted(a.game, os.path.join(conv_dir, "snaps"), max(conv_frames) + 2, a.press, [j + 1 for j in conv_frames])
            run_emulator(a, os.path.join(ref_dir, "snaps"), max(ref_frames) + 2, ref_press, 0, ref_frames)
        analyze(ref_dir, conv_dir, a.out, title, snapper)


# ---------------------------------------------------------------- side-by-side video

def pick_clip(ref, conv, local, lag, max_s=45.0, min_s=8.0):
    """The longest stretch (converted seconds) where the two pictures match,
    ending before they drift apart. Returns (start, end)."""
    diff, _ = aligned_picture_diff(ref, conv, local, lag)
    k = 120                                # 2 s: a passing glitch doesn't end the clip
    sm = np.convolve(np.nan_to_num(diff, nan=99.0), np.ones(k) / k, mode="same")
    moving = np.zeros(conv.n, bool)
    moving[1:] = conv.hash[1:] != conv.hash[:-1]
    mv = np.convolve(moving.astype(float), np.ones(120) / 120, mode="same")
    active = (mv > 0.02) & (conv.gray.mean(axis=1) > 6)
    # "Matching" is judged against the game's own usual difference (a colour
    # that differs everywhere raises every frame's difference alike).
    usual = float(np.percentile(sm[active], 25)) if active.sum() > 60 else 10.0
    good = (sm < max(14.0, usual * 1.3)) & (conv.gray.mean(axis=1) > 6)   # a still moment is fine
    best, cur = (0, 0), None
    for j, g in enumerate(np.append(good, False)):
        if g and cur is None:
            cur = j
        elif not g and cur is not None:
            if j - cur > best[1] - best[0]:
                best = (cur, j)
            cur = None
    s0, s1 = best[0] / conv.fps, best[1] / conv.fps
    if s1 - s0 < min_s:                    # nothing clean: the last stretch that has both
        s1 = min(conv.duration(), (ref.n / ref.fps) - lag) - 0.5
        s0 = max(0.0, s1 - max_s)
    s0 = max(0.0, s0 - 1.5)                # a little lead-in
    if s1 - s0 > max_s:
        s1 = s0 + max_s
    return round(s0, 2), round(s1, 2)


def wide_lag(ref, conv, lag, t0, t1, span=30.0):
    """The best console delay for the clip within +-span seconds of `lag`, from
    the picture. A button the console took a moment early or late can skip one
    scene less (or more) there, so its gameplay starts seconds away from the
    last matched screen's delay; a near search never finds that. Captain Quazar,
    with its intro and menus skipped by early presses, started its gameplay
    behind on the console side for good."""
    best = (None, lag)
    for d in np.arange(-span, span + 1e-9, 4.0 / 60):
        dist = picture_distance(ref, conv, lag + d, step=4, t0=t0, t1=t1)
        if dist is not None and (best[0] is None or dist < best[0]):
            best = (dist, lag + d)
    return float(best[1]), best[0]


def fine_lag(ref, conv, lag, t0, t1, span=0.6):
    best = (None, lag)
    for d in np.arange(-span, span + 1e-9, 1.0 / 60):
        dist = picture_distance(ref, conv, lag + d, step=1, t0=t0, t1=t1)
        if dist is not None and (best[0] is None or dist < best[0]):
            best = (dist, lag + d)
    return float(best[1]), best[0]


def frame_size(rec):
    with open(os.path.join(rec, "frames.tsv")) as f:
        parts = f.readline().rstrip("\n").split("\t")
    w, h = parts[2].split("x")
    return int(w), int(h)


def ffmpeg_encode_cmd(ffmpeg, w, h, fps, out):
    return [ffmpeg, "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-r", str(fps),
            "-i", "-", "-c:v", "libx264", "-preset", "veryfast", "-crf", "14", "-pix_fmt", "yuv420p", out]


def record_video_converted(a, frames, scale, out_mp4, w, h):
    exe = os.path.abspath(a.game)
    shutil.rmtree(os.path.join(os.path.dirname(exe), "nvram"), ignore_errors=True)
    game = subprocess.Popen([exe, "--headless"], cwd=os.path.dirname(exe), stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, env=converted_env(None, frames, a.press, None, scale, True))
    enc = subprocess.Popen(ffmpeg_encode_cmd(a.ffmpeg, w * (scale or 1), h * (scale or 1), 60, out_mp4), stdin=game.stdout)
    game.stdout.close()
    enc.wait()
    game.wait()


def record_video_emulator(a, frames, press, out_mp4, w, h, rec):
    os.makedirs(rec, exist_ok=True)
    cmd = [a.runner, a.core, a.disc, rec, "--system", a.system, "--frames", str(frames),
           "--opt", "opera_dsp_threaded=disabled", "--opt", f"opera_bios={a.bios}", *emu_opts(a), "--video", "-"]
    if press:
        cmd += ["--press", press_arg(press)]
    emu = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    enc = subprocess.Popen(ffmpeg_encode_cmd(a.ffmpeg, w, h, 59.94, out_mp4), stdin=emu.stdout)
    emu.stdout.close()
    enc.wait()
    emu.wait()


def find_font():
    for f in (r"C:\Windows\Fonts\segoeuib.ttf", r"C:\Windows\Fonts\arialbd.ttf",
              "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/System/Library/Fonts/Supplemental/Arial Bold.ttf"):
        if os.path.exists(f):
            return f
    return None


def dt_escape(text):
    """Text for ffmpeg's drawtext inside single quotes."""
    return text.replace("\\", "/").replace("'", "\u2019").replace(":", "\\:").replace("%", "\\%")


def sync_curve(ref, conv, clip, lag, nudge_s=0.0, step=1.0 / 60):
    """The console's delay at each output frame of the clip, re-measured every
    second from the picture (short windows, as the report's drift does), so
    the console panel stays in step through gameplay where loading and frame
    pacing make the two drift apart. Windows that cannot be placed (a still
    or looping picture) keep the neighbours' delay; the clip's overall delay
    is the fallback. Returns (times, delays) in converted-game seconds."""
    s0, s1 = clip
    local = [x for x in local_lags(ref, conv, None, None, lag, "picture", win=3.0, hop=1.0, search=1.0)
             if s0 - 3.0 <= x[0] <= s1 + 3.0]
    t = np.arange(s0, s1, step)
    if len(local) >= 2:
        d = lag_at(local, lag, t)
    elif len(local) == 1:
        d = np.full_like(t, local[0][1])
    else:
        d = np.full_like(t, lag)
    # Change gently: at most a quarter of a frame per frame (no visible jumps).
    lim = 0.25 * step
    for k in range(1, len(d)):
        d[k] = min(max(d[k], d[k - 1] - lim), d[k - 1] + lim)
    return t, d + nudge_s


def warp_console(a, src_mp4, dst_mp4, w, h, t, d, fps_ref=59.94):
    """Writes the console panel re-timed by the sync curve: output frame k shows
    the console's frame at (t[k] + d[k]), repeating or skipping a frame where
    the delay changes. The shift is printed in the corner."""
    want = np.round((t + d) * fps_ref).astype(int)
    want = np.maximum.accumulate(np.maximum(want, 0))       # never backwards
    dec = subprocess.Popen([a.ffmpeg, "-loglevel", "error", "-i", src_mp4, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    enc = subprocess.Popen(ffmpeg_encode_cmd(a.ffmpeg, w, h, 60, dst_mp4), stdin=subprocess.PIPE)
    size = w * h * 3
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        Image = None
    cur_i, cur = -1, bytes(size)
    for k, i in enumerate(want):
        while cur_i < i:
            buf = dec.stdout.read(size)
            if len(buf) < size:
                break
            cur, cur_i = buf, cur_i + 1
        frame = cur
        if Image is not None:
            im = Image.frombytes("RGB", (w, h), frame)
            dr = ImageDraw.Draw(im)
            txt = f"sync {d[k]:+.2f} s"
            dr.rectangle([2, h - 13, 6 + 6 * len(txt), h - 2], fill=(0, 0, 0))
            dr.text((4, h - 13), txt, fill=(169, 175, 184))
            frame = im.tobytes()
        enc.stdin.write(frame)
    enc.stdin.close()
    dec.stdout.close()
    dec.kill()
    enc.wait()


def compose(a, parts, audio_conv, audio_emu, clip, lag, title, out_path, big, console_start=None):
    """parts: list of (mp4, label, colour, native_scale). Every panel is shown
    at big x 320x240, scaled up nearest-neighbour when smaller. With
    audio_emu None there is no console: every panel starts at the clip's
    start and the video has only the converted game's sound."""
    console = audio_emu is not None
    s0, s1 = clip
    dur = s1 - s0
    pw, ph = 320 * big, 240 * big
    bar = 50 if big == 2 else 80
    fs, tfs = (22, 16) if big == 2 else (34, 26)
    font = find_font()
    ff = f"fontfile='{font.replace(chr(92), '/').replace(':', chr(92) + ':')}':" if font else ""
    inputs, chains = [], []
    for k, (mp4, label, colour, scale) in enumerate(parts):
        start = (s0 + lag if console_start is None else console_start) if (k == 0 and console) else s0
        inputs += ["-ss", f"{start:.3f}", "-t", f"{dur:.3f}", "-i", mp4]
        sc = f"scale={pw}:{ph}:flags=neighbor" if scale < big else "null"
        chains.append(f"[{k}:v]fps=60,{sc},pad={pw}:{ph + bar}:0:{bar}:color=0x16191D,"
                      f"drawtext={ff}text='{dt_escape(label)}':fontcolor={colour}:fontsize={fs}:x=(w-tw)/2:y={bar * 28 // 100}[p{k}]")
    n = len(parts)
    gap = 8 if big > 2 else 8
    layout = "|".join(f"{k * (pw + gap)}_0" for k in range(n))
    na = len(parts)
    inputs += ["-ss", f"{s0:.3f}", "-t", f"{dur:.3f}", "-i", audio_conv]
    if console:
        inputs += ["-ss", f"{s0 + lag:.3f}", "-t", f"{dur:.3f}", "-i", audio_emu]
    stack = "".join(f"[p{k}]" for k in range(n))
    stacked = f"{stack}xstack=inputs={n}:layout={layout}:fill=0x262A31," if n > 1 else f"{stack}null,"  # one panel: nothing to stack
    chains.append(f"{stacked}"
                  f"drawtext={ff}text='{dt_escape(title)}  %{{pts\\:hms}}':fontcolor=white:fontsize={tfs}:"
                  f"x=(w-tw)/2:y=h-{tfs + 16}:box=1:boxcolor=0x000000@0.5[v]")
    script = os.path.join(a.out, "filter.txt")
    with open(script, "w", encoding="utf-8") as f:
        f.write(";\n".join(chains))
    audio = ["-map", f"{na}:a"] + (["-map", f"{na + 1}:a"] if console else [])
    meta = ["-metadata:s:a:0", "title=3DO to PC (converted)", "-disposition:a:0", "default"]
    if console:
        meta += ["-metadata:s:a:1", "title=Console (emulator)", "-disposition:a:1", "0"]
    cmd = [a.ffmpeg, "-y", "-loglevel", "error"] + inputs + [
        *filter_script_args(a.ffmpeg, script), "-map", "[v]", *audio,
        "-c:v", "libx264", "-preset", "veryfast", "-crf", "18", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "160k",
        *meta, "-movflags", "+faststart", out_path]
    subprocess.run(cmd, check=True)


def filter_script_args(ffmpeg, script):
    """ffmpeg 7 reads a filter graph from a file with -/filter_complex; ffmpeg 8
    dropped the older -filter_complex_script, which 6 and earlier need."""
    try:
        out = subprocess.run([ffmpeg, "-hide_banner", "-version"], capture_output=True, text=True).stdout
        major = int(out.split("version", 1)[1].strip().lstrip("n").split(".")[0].split("-")[0])
    except (OSError, ValueError, IndexError):
        major = 7
    return ["-/filter_complex", script] if major >= 7 else ["-filter_complex_script", script]


def press_start_s(press):
    """Seconds into the converted game of the first press, or None."""
    items = press_items(press) if press else []
    return min(it[0] for it in items) / CONV_FPS if items else None


def cmd_video_pc_only(a):
    a.bios = choose_bios(a, use_game(a.game))
    """3DO to PC on its own (no console): 1x, 4x, or 1x next to 4x. The game is
    recorded once for its sound and length, then once per panel; it runs the
    same each time, so the panels match frame for frame."""
    title = a.title or os.path.splitext(os.path.basename(getattr(a, "disc_name", "") or a.disc or a.game))[0]
    conv_dir = os.path.join(a.out, "converted")
    shutil.rmtree(conv_dir, ignore_errors=True)
    progress(5, "recording 3DO to PC...")
    run_converted(a.game, conv_dir, a.frames, a.press)
    conv = Rec(conv_dir)
    end = conv.duration()
    if a.clip:
        c0, _, c1 = a.clip.partition("-")
        clip = (float(c0), min(float(c1), end))
    else:
        # From just before the first button (the gameplay) for up to --max-seconds.
        first = press_start_s(a.press)
        s0 = max(0.0, first - 2.0) if first is not None else 0.0
        clip = (s0, min(end, s0 + a.max_seconds))
    print(f"clip {clip[0]:.1f}-{clip[1]:.1f} s of the converted game (3DO to PC only, no console)")
    vids = os.path.join(a.out, "video")
    os.makedirs(vids, exist_ok=True)
    cw, ch = frame_size(conv_dir)
    frames = int((clip[1] + 1) * CONV_FPS)
    parts = []
    if a.layout in ("pc-1x", "pc-both"):
        progress(30, "recording 3DO to PC at 1x...")
        m = os.path.join(vids, "converted_1x.mp4")
        record_video_converted(a, frames, None, m, cw, ch)
        parts.append((m, "3DO to PC - 1x, 320x240" + (", smoothed" if getattr(a, "smooth", False) else ""), "0x5B9BFF", 1))
    if a.layout in ("pc-4x", "pc-both"):
        progress(55, "recording 3DO to PC at 4x...")
        m = os.path.join(vids, "converted_4x.mp4")
        record_video_converted(a, frames, 4, m, cw, ch)
        parts.append((m, "3DO to PC - 4x, 1280x960" + (", HD textures" if getattr(a, "hd", False) else "") + (", smoothed" if getattr(a, "smooth", False) else ""), "0xE0AE3F", 4))
    big = 2 if a.layout == "pc-1x" else 4
    name = {"pc-1x": "1x", "pc-4x": "4x", "pc-both": "1x and 4x"}[a.layout]
    out_path = a.video_out or os.path.join(a.out, f"{title} - 3DO to PC {name}.mp4")
    progress(85, "putting the video together...")
    compose(a, parts, os.path.join(conv_dir, "sound.wav"), None, clip, 0.0, title, out_path, big)
    print("video:", out_path, flush=True)
    progress(100)


def parting_point(ref, conv, clip, lag, search_s=10.0, length=12, worst=7.0, drift_s=1.0, run=3):
    """Where the video stops being comparable: (time in converted-game
    seconds, why) or None. Each second of the clip, the converted game's last
    fifth of a second is looked for on the console within 10 s of the delay.
    When nothing comes close for three seconds in a row, the two games went
    different ways; when the best match keeps sitting more than a second away
    from the clip's delay, they are out of step (the same place, reached at a
    different time: a player a hair off on one side, sliding along a wall
    there and walking clear here). The console panel can't be lined up past
    that point."""
    bad, first, why = 0, None, ""
    t = math.ceil(clip[0])
    while t <= clip[1]:
        j = int(t * conv.fps)
        if j - length + 1 < 0 or j >= conv.n:
            t += 1
            continue
        seq = conv.thumbs[j - length + 1: j + 1]
        moving = float(np.abs(np.diff(seq, axis=0)).mean()) >= 0.15
        k0 = int((t + lag) * ref.fps)
        lo, hi = max(length - 1, k0 - int(search_s * ref.fps)), min(ref.n - 1, k0 + int(search_s * ref.fps))
        best, best_k = None, None
        for k in range(lo, hi + 1, 2):
            d = float(np.abs(ref.thumbs[k - length + 1: k + 1] - seq).mean())
            if best is None or d < best:
                best, best_k = d, k
        reason = ""
        if best is not None and best > worst:
            reason = "different"
        elif best_k is not None and moving and abs(best_k / ref.fps - t - lag) > drift_s:
            reason = "step"
        if reason:
            bad += 1
            if bad == 1:
                first, why = t, reason
            if bad >= run:
                return first, why
        else:
            bad = 0
        t += 1
    return None


def cmd_video(a):
    a.bios = choose_bios(a, use_game(a.game))
    os.makedirs(a.out, exist_ok=True)
    if getattr(a, "hd", False):
        os.environ["TDORT_HD"] = "1"      # every converted-game run below (converted_env copies os.environ)
    if getattr(a, "smooth", False):
        os.environ["TDORT_SMOOTH"] = "1"
    if a.layout.startswith("pc-"):
        with SavesAside(a.game):
            cmd_video_pc_only(a)
        return
    with SavesAside(a.game):
        ref_dir, conv_dir, ref_press, title = record_pair(a)
        ref, conv = Rec(ref_dir), Rec(conv_dir)
        # The delay where the gameplay is: the last matched screen's (or, with
        # no buttons, the overall one), tuned on the picture.
        base = getattr(a, "last_lag", None)
        if base is None:
            al = align(ref, conv)
            base = al[1]
        tail0 = max(0.0, conv.duration() * 0.4)
        lag, _ = fine_lag(ref, conv, base, tail0, conv.duration(), span=1.5)
        if a.clip:
            c0, _, c1 = a.clip.partition("-")
            clip = (float(c0), float(c1))
        else:
            clip = pick_clip(ref, conv, [], lag, a.max_seconds)
        clip_lag, dist = fine_lag(ref, conv, lag, clip[0], clip[1], span=0.5)
        far, far_dist = wide_lag(ref, conv, clip_lag, clip[0], clip[1])
        if far_dist is not None and (dist is None or far_dist < 0.7 * dist) and abs(far - clip_lag) > 0.5:
            near = clip_lag
            clip_lag, dist = fine_lag(ref, conv, far, clip[0], clip[1], span=0.2)
            print(f"the console's gameplay is {clip_lag - near:+.2f} s away from the last matched screen's delay; using that")
        print(f"clip {clip[0]:.1f}-{clip[1]:.1f} s of the converted game; console {clip_lag:.2f} s later "
              f"(picture difference {dist if dist is None else round(dist, 1)})")
        vids = os.path.join(a.out, "video")
        os.makedirs(vids, exist_ok=True)
        cw, ch = frame_size(conv_dir)
        ew, eh = frame_size(ref_dir)
        conv_frames = int((clip[1] + 1) * CONV_FPS)
        nudge_s = a.nudge / 59.94
        if a.no_sync:
            sync = None
            print(f"one delay for the whole clip (--no-sync), nudged {a.nudge:+d} frames")
        else:
            sync = sync_curve(ref, conv, clip, clip_lag, nudge_s)
            print(f"console delay through the clip: {sync[1].min():.2f} to {sync[1].max():.2f} s "
                  f"(re-measured every second{f', nudged {a.nudge:+d} frames' if a.nudge else ''})")
        last = (sync[0][-1] + sync[1][-1]) if sync else clip[1] + clip_lag + nudge_s
        emu_frames = int((max(clip[1] + clip_lag, last) + 1) * 59.94)
        parts = []
        progress(70, "recording the console for the video...")
        emu_mp4 = os.path.join(vids, "console.mp4")
        record_video_emulator(a, emu_frames, ref_press, emu_mp4, ew, eh, os.path.join(vids, "console_rec"))
        console_start = None
        if sync:
            progress(76, "keeping the console in step...")
            synced = os.path.join(vids, "console_synced.mp4")
            warp_console(a, emu_mp4, synced, ew, eh, sync[0], sync[1])
            emu_mp4, console_start = synced, 0.0
        elif a.nudge:
            console_start = clip[0] + clip_lag + nudge_s
        parts.append((emu_mp4, "3DO console (Opera emulator, FZ-1 BIOS) - 320x240", "0xA9AFB8", 1))
        if a.layout in ("1x", "both"):
            progress(78, "recording 3DO to PC at 1x...")
            m = os.path.join(vids, "converted_1x.mp4")
            record_video_converted(a, conv_frames, None, m, cw, ch)
            parts.append((m, "3DO to PC - 1x, 320x240" + (", smoothed" if getattr(a, "smooth", False) else ""), "0x5B9BFF", 1))
        if a.layout in ("4x", "both"):
            progress(85, "recording 3DO to PC at 4x...")
            m = os.path.join(vids, "converted_4x.mp4")
            record_video_converted(a, conv_frames, 4, m, cw, ch)
            parts.append((m, "3DO to PC - 4x, 1280x960" + (", HD textures" if getattr(a, "hd", False) else "") + (", smoothed" if getattr(a, "smooth", False) else ""), "0xE0AE3F", 4))
        big = 4 if a.layout in ("4x", "both") else 2     # panel size: 1280x960, or 640x480 for 1x only
        out_path = a.video_out or os.path.join(a.out, f"{title} - console vs 3DO to PC {a.layout}.mp4")
        progress(93, "putting the video together...")
        compose(a, parts, os.path.join(conv_dir, "sound.wav"), os.path.join(ref_dir, "sound.wav"),
                clip, clip_lag + nudge_s, title, out_path, big, console_start)
        print("video:", out_path, flush=True)
        part = parting_point(ref, conv, clip, clip_lag)
        if part is not None:
            at = part[0] - clip[0]
            what = ("the two games went different ways (the same buttons led somewhere else)" if part[1] == "different" else
                    "the two games are out of step (the same places, reached at different times)")
            note = f"note: from {int(at // 60)}:{int(at % 60):02d} into the video {what}; the comparison holds up to there."
            print(note, flush=True)
            with open(os.path.splitext(out_path)[0] + " - note.txt", "w", encoding="utf-8") as fh:
                fh.write(note + "\n")
        progress(100)


def default_core():
    if os.environ.get("OPERA_CORE"):
        return os.environ["OPERA_CORE"]
    if os.name == "nt":
        for d in (os.path.join(HERE, "core"), os.path.join(os.environ.get("APPDATA", ""), "RetroArch", "cores"),
                  r"C:\RetroArch-Win64\cores", r"C:\Program Files\RetroArch\cores"):
            p = os.path.join(d, "opera_libretro.dll")
            if os.path.exists(p):
                return p
        return os.path.join(HERE, "core", "opera_libretro.dll")
    return "opera_libretro.so"


def default_runner():
    if os.environ.get("REF_RUNNER"):
        return os.environ["REF_RUNNER"]
    return os.path.join(HERE, "ref_runner.exe" if os.name == "nt" else "ref_runner")


# Discs in a .zip, .7z or .rar: Opera can't read those (a .chd it reads
# itself), so the converter's CLI unpacks them to a temporary folder first.
PACKED_EXTS = (".zip", ".7z", ".rar")


def default_converter():
    if os.environ.get("TDO_CLI"):
        return os.environ["TDO_CLI"]
    name = "3DO to PC CLI.exe" if os.name == "nt" else "3DO to PC CLI"
    root = os.path.dirname(os.path.dirname(HERE))           # tools\reference -> the app or source folder
    for d in (root, os.path.join(root, "build"), os.path.dirname(HERE), HERE):
        p = os.path.join(d, name)
        if os.path.exists(p):
            return p
    return name


def unpack_packed_disc(a):
    """For a packed disc, unpacks it and points a.disc at the image inside.
    Returns the temporary folder to delete afterwards, or None."""
    if not a.disc or os.path.splitext(a.disc)[1].lower() not in PACKED_EXTS:
        return None
    tmp = tempfile.mkdtemp(prefix="tdo_cmp_")
    r = subprocess.run([a.converter, "unpack", a.disc, tmp], capture_output=True, text=True)
    m = re.search(r"^Image: (.+)$", r.stdout or "", re.M)
    if r.returncode != 0 or not m:
        shutil.rmtree(tmp, ignore_errors=True)
        sys.exit("could not unpack %s for Opera (%s): %s" % (a.disc, a.converter, (r.stdout + r.stderr).strip()))
    a.disc_name = a.disc             # titles and the region come from the name the user gave
    a.disc = m.group(1).strip()
    print("Unpacked %s for Opera: %s" % (os.path.basename(a.disc_name), a.disc))
    return tmp


def default_system():
    if os.environ.get("OPERA_SYSTEM"):
        return os.environ["OPERA_SYSTEM"]
    return os.path.join(HERE, "bios") if os.path.isdir(os.path.join(HERE, "bios")) else "."


# Japanese games that check for the Kanji ROM (Sword & Sorcery: "this machine has
# no Kanji ROM") stop on that message on a US FZ-1. With one of these files next
# to the BIOS, the emulator is given it, as a Japanese console has it.
# COMPARE_NO_FONT=1 (or --font none): no font ROM, as before.
FONT_ROMS = ("panafz1-kanji.bin", "panafz1j-kanji.bin", "panafz10ja-anvil-kanji.bin")


def font_opts(a):
    font = getattr(a, "font", "") or ""
    if font == "none" or os.environ.get("COMPARE_NO_FONT"):
        return []
    if not font:
        font = next((f for f in FONT_ROMS if os.path.isfile(os.path.join(a.system, f))), "")
    return ["--opt", f"opera_font={font}"] if font else []


# The console a disc was made for, when its BIOS is next to the FZ-1's: some
# games check. Soccer Kid's PAL disc says "only compatible with PAL 3DO
# systems" on a US BIOS, even in PAL mode, so its comparison scored 1.5%.
# COMPARE_OLD_BIOS=1 (or --bios panafz1.bin): always the FZ-1 (U).
EU_BIOSES = ("panafz10e-anvil.bin", "panafz10e-anvil-norsa.bin")
JP_BIOSES = ("panafz1j.bin", "panafz1j-norsa.bin")


def choose_bios(a, pal):
    if a.bios:
        return a.bios
    if not os.environ.get("COMPARE_OLD_BIOS"):
        name = os.path.basename(getattr(a, "disc_name", "") or a.disc or "")
        want = EU_BIOSES if pal else JP_BIOSES if "(Japan" in name else ()
        for b in want:
            if os.path.isfile(os.path.join(a.system, b)):
                return b
    return "panafz1.bin"


def emu_opts(a):
    opts = font_opts(a)
    # Opera seeds the console's random numbers from the clock, so two runs of a
    # game that uses them differ (Mazer's score moved by 6 points from run to
    # run). A fixed seed makes a comparison repeatable. COMPARE_SEED=<number>,
    # or random for the clock.
    opts += ["--opt", "opera_random_seed=" + (os.environ.get("COMPARE_SEED") or "1")]
    if CONV_FPS == 50.0:
        # 50 fields a second, as a PAL console: the 384-wide mode (pal2) for a
        # game that showed 384-wide screens (Powers Kingdom's, torn stripes in
        # the 320-wide one), else pal1. COMPARE_PAL_MODE=pal1/pal2 sets it.
        opts += ["--opt", "opera_region=" + (os.environ.get("COMPARE_PAL_MODE") or PAL_MODE)]
    return opts


def add_common(r):
    r.add_argument("--game", required=True, help="the converted game's executable")
    r.add_argument("--disc", default="", help="the disc image (.iso, .cue, .chd, or a .zip/.7z/.rar holding one); not needed for --layout pc-*")
    r.add_argument("--converter", default=default_converter(), help="3DO to PC CLI, which unpacks a .zip/.7z/.rar disc for Opera")
    r.add_argument("--frames", type=int, default=0, help="converted-game frames to record (60 a second); default: to the end of a recording, else 5 s past the last press, else 1800")
    r.add_argument("--press", default="", help="buttons as for TDORT_PRESS, or @file with them")
    r.add_argument("--core", default=default_core())
    r.add_argument("--runner", default=default_runner())
    r.add_argument("--system", default=default_system(), help="folder with the BIOS")
    r.add_argument("--bios", default="", help="BIOS file in the system folder (default: panafz1.bin, or a European or Japanese one there for a PAL or Japanese disc)")
    r.add_argument("--font", default="", help="Kanji font ROM in the system folder (default: the first of %s found; none: no font ROM)" % ", ".join(FONT_ROMS))
    r.add_argument("--title", default="")
    r.add_argument("--out", required=True)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    add_common(sub.add_parser("run", help="record both and write report.html"))
    v = sub.add_parser("video", help="record both and make a side-by-side video lined up on gameplay")
    add_common(v)
    v.add_argument("--layout", choices=["1x", "4x", "both", "pc-1x", "pc-4x", "pc-both"], default="both",
                   help="console next to 3DO to PC at 1x, at 4x, or both (three panels); "
                        "pc-1x, pc-4x, pc-both: 3DO to PC on its own, no console (no BIOS or emulator needed)")
    v.add_argument("--clip", default="", help="START-END in converted-game seconds (default: picked automatically)")
    v.add_argument("--max-seconds", type=float, default=45.0, help="longest clip to pick automatically")
    v.add_argument("--ffmpeg", default=os.environ.get("FFMPEG", "ffmpeg"))
    v.add_argument("--video-out", default="", help="the .mp4 to write")
    v.add_argument("--nudge", type=int, default=0,
                   help="shift the console side by N frames (+ shows it later in its run, - earlier)")
    v.add_argument("--no-sync", action="store_true",
                   help="one delay for the whole clip instead of re-measuring it every second")
    v.add_argument("--smooth", action="store_true",
                   help="record 3DO to PC with the pause menu's Smoothing on (off by default: the picture as drawn)")
    v.add_argument("--hd", action="store_true",
                   help="use the game's HD texture pack (textures\\ in its folder) in the 2x-4x panels; off by default")
    an = sub.add_parser("analyze")
    an.add_argument("emulator")
    an.add_argument("converted")
    an.add_argument("out")
    an.add_argument("--title", default="Comparison")
    a = p.parse_args()
    if getattr(a, "press", "").startswith("@"):
        with open(a.press[1:], encoding="utf-8-sig") as f:     # one or more presses a line; # starts a comment
            items = []
            for line in f:
                line = line.split("#", 1)[0]
                items += [x.strip() for x in line.split(",") if x.strip()]
            a.press = ",".join(items)
            if not a.frames:   # a recording ends with "# end: ... at frame N"
                f.seek(0)
                m = re.findall(r"#\s*end:.*at frame (\d+)", f.read())
                if m:
                    a.frames = int(m[-1])
    if not getattr(a, "frames", 1):
        ends = [int(x) for x in re.findall(r"(?:^|,)\s*(?:\d+-)?(\d+):", getattr(a, "press", ""))]
        a.frames = max(ends) + 300 if ends else 1800
    if a.cmd in ("run", "video") and not a.disc and not getattr(a, "layout", "").startswith("pc-"):
        p.error("--disc is needed for the console side (only --layout pc-* works without it)")
    unpacked = unpack_packed_disc(a) if a.cmd in ("run", "video") else None
    try:
        if a.cmd == "run":
            cmd_run(a)
        elif a.cmd == "video":
            cmd_video(a)
        else:
            analyze(a.emulator, a.converted, a.out, a.title)
    finally:
        if unpacked:
            shutil.rmtree(unpacked, ignore_errors=True)


if __name__ == "__main__":
    main()

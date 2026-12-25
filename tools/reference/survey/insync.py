# insync.py EMU_DIR CONV_DIR [OFFSET] : pictures matching when the offset may follow the game.
# compare.py's score holds one offset for the whole run, so a game that stays in step but sits
# 0.1 s off it in one scene loses points. Here each 2 s of the converted run takes its own best
# offset, within 3 s of OFFSET (console_ahead_s; default: the summary.json beside CONV_DIR), and
# the offsets are printed when they move by more than 0.1 s: a slope is a speed difference, a
# step is a wait of another length.
import sys, os, json, numpy as np
def load(d):
    t = np.fromfile(d + '/thumbs.bin', np.uint8); n = len(t) // 3600
    return t[:n * 3600].reshape(n, 3600).astype(np.int16)
e, c = load(sys.argv[1]), load(sys.argv[2])
off = float(sys.argv[3]) if len(sys.argv) > 3 else json.load(open(os.path.join(sys.argv[2], '..', 'summary.json')))['console_ahead_s']
o, W, R = round(off * 60), 120, 180
good = total = 0; last = None; moves = []; prev = o
for a in range(300, len(c) - W, W):
    i = np.arange(a, a + W, 6); best = None
    for k in sorted(range(o - R, o + R + 1), key=lambda k: abs(k - prev)):   # nearest to the last offset first: still scenes don't wander
        j = i + k
        if j[0] < 0 or j[-1] >= len(e): continue
        d = np.abs(e[j] - c[i]).mean(1); s = ((d < 12).mean(), -d.mean())
        if best is None or s[0] > best[0][0] + 1e-9 or (s[0] > best[0][0] - 1e-9 and s[1] > best[0][1] + 0.3): best = (s, k)
    if best is None: break
    good += best[0][0] * len(i); total += len(i)
    if best[0][0] > 0.5:
        prev = best[1]
        if last is None or abs(prev - last) > 6: moves.append('%ds:%+.2f' % (a // 60, prev / 60)); last = prev
print('in step %.1f%% of pictures; offsets %s' % (100 * good / max(1, total), ' '.join(moves)))

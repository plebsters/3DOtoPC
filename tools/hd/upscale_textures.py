"""Make an HD texture pack from a game's dumped pictures, with an AI upscaler.

   1. Collect the pictures into  textures\\dump  next to the game's .exe:
        "3DO to PC CLI" textures <game folder>    reads the ones in the disc files;
      and/or play the game with that folder there (or TDORT_DUMP_TEXTURES=1):
      every new picture the game draws is saved, as <fingerprint>.png.
   2. Upscale them into the pack (textures\\ next to the .exe):

        python upscale_textures.py <game>\\textures\\dump <game>\\textures --model EDSR_x4.pb

   3. Play at Detail 2x-4x (F12). The pause menu's "HD textures" turns the pack
      off and on, to compare.

The upscaler is OpenCV's EDSR super-resolution network (runs on the CPU, about
2 seconds a picture). Needs:  pip install "opencv-contrib-python-headless<5" numpy
and the model file EDSR_x4.pb (38 MB) from https://github.com/Saafke/EDSR_Tensorflow
(models folder). --model nearest makes a pack that just enlarges each picture,
pixel for pixel: it should look exactly like the game without a pack (a check
that the pack is picked up). Any other tool works too: a pack is just PNG files
with the dumped names, any size, with transparency where the dump has it.

The pictures are the game's own art: keep packs made from your discs to yourself.
"""
import argparse
import os
import shutil
import sys
import time


WRAP_PAD = 16


def repeats(rgb, alpha):
    """(across, down): the picture repeats seamlessly that way, as the launcher decides
    (TexturesWindow.Repeats): no transparency, and the jump from its last column to its
    first no bigger than the biggest jump between neighbouring columns inside it."""
    import numpy as np
    h, w = rgb.shape[:2]
    if w < 8 or h < 8 or (alpha < 255).any():
        return False, False
    f = rgb.astype(np.float32)
    col = np.abs(np.diff(f, axis=1)).mean(axis=(0, 2))
    row = np.abs(np.diff(f, axis=0)).mean(axis=(1, 2))
    return (np.abs(f[:, -1] - f[:, 0]).mean() <= col.max(), np.abs(f[-1] - f[0]).mean() <= row.max())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dump", help="the textures\\dump folder")
    ap.add_argument("pack", help="the textures folder to write the pack into")
    ap.add_argument("--model", default="EDSR_x4.pb", help="EDSR_x4.pb, or 'nearest'")
    ap.add_argument("--scale", type=int, default=4, help="for --model nearest (EDSR_x4 is always 4)")
    ap.add_argument("--force", action="store_true", help="redo pictures already in the pack")
    a = ap.parse_args()
    import numpy as np
    import cv2
    os.makedirs(a.pack, exist_ok=True)
    sr = None
    if a.model != "nearest":
        if not hasattr(cv2, "dnn_superres"):
            sys.exit('needs OpenCV with the contrib modules: pip install "opencv-contrib-python-headless<5"')
        sr = cv2.dnn_superres.DnnSuperResImpl_create()
        sr.readModel(a.model)
        sr.setModel("edsr", 4)
    names = sorted(f for f in os.listdir(a.dump) if f.lower().endswith(".png"))
    t0, done = time.time(), 0
    for i, f in enumerate(names):
        out = os.path.join(a.pack, f)
        if os.path.exists(out) and not a.force:
            continue
        im = cv2.imread(os.path.join(a.dump, f), cv2.IMREAD_UNCHANGED)
        if im is None:
            continue
        if im.ndim == 2:
            im = cv2.cvtColor(im, cv2.COLOR_GRAY2BGRA)
        if im.shape[2] == 3:
            im = np.dstack([im, np.full(im.shape[:2], 255, np.uint8)])
        rgb, alpha = im[:, :, :3], im[:, :, 3]
        if sr is None:
            s = a.scale
            up = cv2.resize(rgb, (rgb.shape[1] * s, rgb.shape[0] * s), interpolation=cv2.INTER_NEAREST)
            ua = cv2.resize(alpha, (up.shape[1], up.shape[0]), interpolation=cv2.INTER_NEAREST)
        else:
            # Transparent pixels are filled from their neighbours first, so the
            # network doesn't pull the empty colour into the picture's edges.
            hole = (alpha < 128).astype(np.uint8)
            if hole.any() and not hole.all():
                rgb = cv2.inpaint(rgb, hole, 3, cv2.INPAINT_TELEA)
            # A picture that repeats (a wall) is wrapped around itself first and cut back
            # after, so its edges are made knowing what comes next: no seams where copies meet.
            rx, ry = repeats(rgb, alpha)
            px, py = (min(WRAP_PAD, rgb.shape[1]) if rx else 0), (min(WRAP_PAD, rgb.shape[0]) if ry else 0)
            up = sr.upsample(np.pad(rgb, ((py, py), (px, px), (0, 0)), mode="wrap") if px or py else rgb)
            if px or py:
                k = up.shape[1] // (rgb.shape[1] + 2 * px)
                up = up[py * k:py * k + rgb.shape[0] * k, px * k:px * k + rgb.shape[1] * k]
            if (alpha < 255).any():
                # The outline upscaled by the network too (as a black-and-white picture), so the
                # edge follows the shape instead of the original pixels' steps.
                m = np.where(alpha >= 128, 255, 0).astype(np.uint8)
                um = sr.upsample(cv2.merge([m, m, m]))
                ua = cv2.cvtColor(um, cv2.COLOR_BGR2GRAY) if um.shape[:2] == up.shape[:2] else \
                    cv2.resize(alpha, (up.shape[1], up.shape[0]), interpolation=cv2.INTER_CUBIC)
            else:
                ua = np.full(up.shape[:2], 255, np.uint8)
            ua = np.where(ua >= 128, 255, 0).astype(np.uint8)
        cv2.imwrite(out, np.dstack([up, ua]))
        # The colours (.plut) and rows (.rows) the dump keeps beside a picture
        # go into the pack too: with them the game finds the picture when it
        # draws it shaded or cropped.
        for ext in (".plut", ".rows"):
            side = os.path.join(a.dump, f[:-4] + ext)
            if os.path.exists(side):
                shutil.copyfile(side, os.path.join(a.pack, f[:-4] + ext))
        done += 1
        print(f"{i + 1}/{len(names)} {f}", flush=True)
    print(f"{done} pictures upscaled in {time.time() - t0:.0f} s into {a.pack}")


if __name__ == "__main__":
    main()

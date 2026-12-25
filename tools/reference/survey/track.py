# track.py EMU_DIR CONV_DIR FROM TO STEP : for converted seconds, the emulator second whose
# 40x30 thumbnail matches best (shows drift, loops and skipped scenes).
import sys,numpy as np
def load(d):
    t=np.fromfile(d+'/thumbs.bin',np.uint8); n=len(t)//3600; return t[:n*3600].reshape(n,3600).astype(np.int16)
e=load(sys.argv[1]);c=load(sys.argv[2])
fps=60.0
for ct in range(int(sys.argv[3]),int(sys.argv[4]),int(sys.argv[5])):
    i=int(ct*fps)
    if i>=len(c): break
    d=np.abs(e-c[i]).mean(1); j=int(np.argmin(d))
    print(f"conv {ct:4d}s -> emu {j/fps:7.2f}s (diff {d[j]:5.1f}) offset {j/fps-ct:+6.2f}")

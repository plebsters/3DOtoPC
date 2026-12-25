# picrate.py EMU/frames.tsv CONV/frames.tsv OFFSET A B : new pictures per second in 5 s steps.
import sys
def rate(p,a,b,fps):
    h=[l.split('\t')[1] for l in open(p)]
    a=int(a*fps); b=int(b*fps); n=sum(1 for i in range(a+1,b) if h[i]!=h[i-1]); return n/((b-a)/fps)
e,c,off=sys.argv[1],sys.argv[2],float(sys.argv[3])
for t in range(int(sys.argv[4]),int(sys.argv[5]),5):
    print(f"{t:4}s conv {rate(c,t,t+5,60):5.1f}  emu {rate(e,t+off,t+off+5,59.94):5.1f}")

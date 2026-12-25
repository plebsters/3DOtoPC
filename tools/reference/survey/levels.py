# levels.py EMU.wav CONV.wav OFFSET : loudness in 4 s windows (40 Hz high-pass), emulator vs converted;
# OFFSET = console_ahead_s from compare.py's summary.json.
import numpy as np, wave, sys
def rd(p):
    w=wave.open(p); x=np.frombuffer(w.readframes(w.getnframes()),'<i2').reshape(-1,2).astype(float); return x
def hp(x):
    X=np.fft.rfft(x,axis=0); f=np.fft.rfftfreq(len(x),1/44100); X[f<40]=0; return np.fft.irfft(X,len(x),axis=0)
emu=hp(rd(sys.argv[1])); conv=hp(rd(sys.argv[2])); off=float(sys.argv[3])
print('peak emu',np.abs(emu).max().round(),'conv',np.abs(conv).max().round())
o=int(off*44100); n=min(len(conv),len(emu)-o)
for t in range(0,n-44100*4,44100*4):
    e=emu[o+t:o+t+44100*4]; c=conv[t:t+44100*4]
    re,rc=e.std(),c.std()
    if re<20 and rc<20: continue
    print(f'{t/44100:5.0f}s emu {20*np.log10(re+1e-9):6.1f} conv {20*np.log10(rc+1e-9):6.1f} diff {20*np.log10((rc+1e-9)/(re+1e-9)):+5.1f}  L/R emu {20*np.log10(e[:,0].std()/e[:,1].std()+1e-9):+4.1f} conv {20*np.log10(c[:,0].std()/c[:,1].std()+1e-9):+4.1f}')

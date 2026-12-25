# bands.py EMU.wav CONV.wav OFFSET A B : level per frequency band over converted seconds A..B.
import wave,numpy as np,sys
r=44100
def L(p):
    w=wave.open(p); x=np.frombuffer(w.readframes(w.getnframes()),np.int16).reshape(-1,2).astype(float)[:,0]; return x-np.median(x)
emu,conv,off,a,b=sys.argv[1],sys.argv[2],float(sys.argv[3]),float(sys.argv[4]),float(sys.argv[5])
E_=L(emu); C=L(conv)
def ps(x):
    n=8192; w=np.hanning(n); P=0;k=0
    for i in range(0,len(x)-n,n//2): P=P+np.abs(np.fft.rfft(x[i:i+n]*w))**2; k+=1
    return P/k
pe=ps(E_[int((a+off)*r):int((b+off)*r)]); pc=ps(C[int(a*r):int(b*r)]); f=np.fft.rfftfreq(8192,1/r)
edges=[40,80,120,160,200,250,315,400,500,630,800,1000,1250,1600,2000,2500,3150,4000,5000,6300,8000,12000]
print('band    emu dB  conv dB  diff')
for lo,hi in zip(edges,edges[1:]):
    m=(f>=lo)&(f<hi); e=10*np.log10(pe[m].sum()+1); c=10*np.log10(pc[m].sum()+1)
    print('%5d-%-5d %6.1f %7.1f %+6.1f'%(lo,hi,e,c,c-e))
def peaks(P,n=8):
    pk=[]
    for i in np.argsort(P)[::-1]:
        if f[i]>30 and all(abs(f[i]-q)>12 for q in pk): pk.append(f[i])
        if len(pk)==n: break
    return sorted(round(x) for x in pk)
print('emu peaks',peaks(pe)); print('conv peaks',peaks(pc))

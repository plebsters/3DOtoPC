# play_presses.py SEED FRAMES > press.txt: presses for a long run without the emulator
# (TDORT_PRESS=@press.txt), through the menus, then play like a person would.
# Play is always pressed twice, so a pause is ended again.
import random,sys
seed,frames=int(sys.argv[1]),int(sys.argv[2]);R=random.Random(seed);f=300;o=[]
add=lambda a,n,b:o.append('%d-%d:%s'%(a,a+n,b))
while f<2700:                                   # films, titles and menus
    add(f,6,R.choice('AAAAPCB'));f+=R.randint(70,130)
while f<frames-70:                             # play
    n=R.randint(40,150);add(f,n,R.choice('UUDLR'))
    g=f+4
    while g<f+n-10: add(g,6,R.choice('AAABBCClr'));g+=R.randint(12,45)
    f+=n+R.randint(2,12)
    if R.random()<.03: add(f+20,6,'P');add(f+80,6,'P');f+=140
print('\n'.join(o))

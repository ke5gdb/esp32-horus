"""Measure the pips in a recording saved by horus_rx.py --out: time, length, level, frequency."""
import sys,numpy as np
f=sys.argv[1]; r=np.fromfile(f,np.int16).astype(float); x=r[0::2]+1j*r[1::2]; fs=48000
x=x*np.exp(-2j*np.pi*2500*np.arange(len(x))/fs)   # lowest tone nominal -> 0 Hz
n=96; m=len(x)//n; e=(abs(x[:m*n].reshape(m,n))**2).mean(1) # 2 ms
nf=np.percentile(e,20); on=e>max(nf*30,e.max()*1e-3)
d=np.diff(np.r_[0,on.astype(int),0]); a=np.flatnonzero(d==1); b=np.flatnonzero(d==-1)
prev=None; print("t s, len ms, level dB, snr dB, freq Hz, first10ms, last10ms offsets, spread")
for i,j in zip(a,b):
    L=(j-i)*2
    if L<6: print(f"{i*.002:7.3f} BLIP {L} ms {10*np.log10(e[i:j].max()/32767**2):.1f} dB"); continue
    s=x[i*n:j*n]; lev=10*np.log10((abs(s)**2).mean()/32767**2); sn=10*np.log10((abs(s)**2).mean()/nf)
    if L>250: print(f"{i*.002:7.3f} PACKET {L} ms {lev:.1f}"); continue
    s=s[n:-n]; k=480
    fr=[np.angle((s[q+1:q+k]*s[q:q+k-1].conj()).sum())*fs/2/np.pi for q in range(0,len(s)-k+1,k)]
    fr=np.array(fr); print(f"{i*.002:7.3f} {L:4d} {lev:6.1f} {sn:5.1f} {np.median(fr):8.1f}  {fr[0]-np.median(fr):6.1f} {fr[-1]-np.median(fr):6.1f} {np.ptp(fr):6.1f}")

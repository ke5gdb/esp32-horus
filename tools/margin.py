"""Decode rate against added noise, with the recorded drift kept and removed.

Run with a Python that has horusdemodlib:
    python margin.py <spacing Hz | none> <recording from horus_rx.py> "<SNRs in dB>"
"""
import sys,os,warnings; warnings.filterwarnings("ignore")
import numpy as np
from horusdemodlib.demod import HorusLib, Mode
sp=None if sys.argv[1]=="none" else int(sys.argv[1]); f=sys.argv[2]
FS,SPS=48000,480
raw=np.fromfile(f,np.int16).astype(np.float32); x=raw[0::2]+1j*raw[1::2]
pw=np.convolve(abs(x)**2,np.ones(SPS)/SPS,'same'); on=np.flatnonzero(np.diff(np.r_[0,pw>pw.max()/4,0].astype(int)))
pk=[]
for a,b in zip(on[::2],on[1::2]):
    if b-a<3*FS: continue
    best=None
    for off in range(0,SPS,24):
        n=(b-a-off)//SPS; g=x[a+off:a+off+n*SPS].reshape(n,SPS)[:,24:-24]
        s=abs(np.fft.fft(g*np.hanning(432),16384,axis=1)); q=(s.max(1)/np.sqrt((s**2).mean(1))).mean()
        if best is None or q>best[0]: best=q,off,np.fft.fftfreq(16384,1/FS)[s.argmax(1)]
    d=np.unwrap(best[2]/270*2*np.pi)/(2*np.pi)*270; d-=d[0]
    y=x[a:b]; t=np.arange(len(y)); dd=np.interp(t,best[1]+SPS*(np.arange(len(d))+.5),d)
    pk.append((y,y*np.exp(-2j*np.pi*np.cumsum(dd)/FS)))
def dec(z):
    ok=[0]
    def cb(fr): ok[0]|=bool(fr.crc_pass)
    k={} if sp is None else dict(tone_spacing=sp)
    with HorusLib(mode=Mode.BINARY,stereo_iq=True,sample_rate=FS,rate=100,callback=cb,**k) as h:
        h.set_estimator_limits(100,6000); z=z/abs(z).max()*16000
        o=np.empty(2*len(z),np.int16); o[::2],o[1::2]=z.real,z.imag; h.add_samples(o.tobytes())
    return ok[0]
R=6
for name,i in (("as sent",0),("drift removed",1)):
    out=[]
    for snr in map(float,sys.argv[3].split(",")):
        g=0
        for j,p in enumerate(pk):
            y=p[i]; P=np.mean(abs(y)**2)
            for r in range(R):
                rng=np.random.default_rng(1000*j+r); N=len(y)+2*FS
                z=(rng.normal(size=N)+1j*rng.normal(size=N))*np.sqrt(P*FS/2500/10**(snr/10)/2)
                z[FS//2:FS//2+len(y)]+=y; g+=dec(z)
        out.append(f"{snr:+g} dB {g}/{R*len(pk)}")
    print("spacing",sp,name,"| SNR in 2.5 kHz:",", ".join(out),flush=True)

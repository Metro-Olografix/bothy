#!/usr/bin/env python3
"""Convert a local image to the exact 240x320 1-bit Bothy SD wallpaper BMP.

Default: perceptual direct binary search (DBS); all processing is local.
Dependencies: Pillow and NumPy. No firmware-side image decoder is needed.
"""
import argparse
from pathlib import Path
import numpy as np
from PIL import Image, ImageOps

SIZE=(240,320)
WINDOW=(240,141)
WINDOW_Y=117

def prepare(path, window=False, contain=False):
    with Image.open(path) as src:
        rgba=ImageOps.exif_transpose(src).convert("RGBA")
        paper=Image.new("RGBA",rgba.size,"white")
        paper.alpha_composite(rgba)
        image=paper.convert("L")
        size=WINDOW if window else SIZE
        if contain:
            image=ImageOps.pad(image,size,Image.Resampling.LANCZOS,color=255)
        else:
            image=ImageOps.fit(image,size,Image.Resampling.LANCZOS)
        return np.asarray(image,dtype=np.float64)/255

def diffuse(g, mode="stucki"):
    """Serpentine error diffusion; preserve exact black and paper white."""
    h,w=g.shape
    work=g.copy()
    b=np.zeros((h,w),np.uint8)
    if mode=="stucki":
        weights=[(0,1,8),(0,2,4),(1,-2,2),(1,-1,4),(1,0,8),
                 (1,1,4),(1,2,2),(2,-2,1),(2,-1,2),(2,0,4),(2,1,2),(2,2,1)]
        denom=42
    else:
        weights=[(0,1,7),(1,-1,3),(1,0,5),(1,1,1)]
        denom=16
    for y in range(h):
        direction=1 if y%2==0 else -1
        for x in range(w) if direction==1 else range(w-1,-1,-1):
            v=work[y,x]
            value=int(g[y,x]==1) if g[y,x] in (0,1) else int(v>=0.5)
            b[y,x]=value
            error=v-value
            for dy,dx,k in weights:
                yy,xx=y+dy,x+dx*direction
                if yy<h and 0<=xx<w:
                    work[yy,xx]+=error*k/denom
    return b

def kernel():
    """Autocorrelation of a pair of finite, normalized Gaussian visual filters."""
    u=np.arange(-2,3,dtype=np.float64)
    result=np.zeros((9,9),dtype=np.float64)
    for sigma,weight in ((0.75,0.65),(1.2,0.35)):
        a=np.exp(-u*u/(2*sigma*sigma)); a/=a.sum()
        corr=np.convolve(a,a[::-1])
        result+=weight*np.outer(corr,corr)
    return result

def gradient(residual,k):
    h,w=residual.shape
    r=k.shape[0]//2
    acc=np.zeros((h+2*r,w+2*r),dtype=np.float64)
    for y in range(2*r+1):
        for x in range(2*r+1):
            acc[y:y+h,x:x+w]+=residual*k[y,x]
    return acc

def energy(g,b):
    k=kernel();r=k.shape[0]//2
    residual=b.astype(np.float64)-g
    h,w=g.shape
    return float(np.mean(residual*gradient(residual,k)[r:r+h,r:r+w]))

def dbs(g,passes=6):
    """Bounded, deterministic DBS: minimize multiscale Gaussian filtered error.

    Every accepted toggle or nearest-neighbor exchange strictly decreases the
    objective. See Analoui & Allebach (1992), 'Model-based halftoning using
    direct binary search'. This is an independent, finite-kernel implementation.
    """
    b=min((diffuse(g,"stucki"),diffuse(g,"floyd")),key=lambda candidate:energy(g,candidate))
    k=kernel();r=k.shape[0]//2;center=k[r,r]
    h,w=g.shape
    movable=(g>0)&(g<1)
    acc=gradient(b.astype(np.float64)-g,k)
    gp=acc[r:r+h,r:r+w]
    neighbors=[(dy,dx,2*(center-k[r+dy,r+dx]))
               for dy in (-1,0,1) for dx in (-1,0,1) if dy or dx]
    for sweep in range(passes):
        changes=0
        for y in (range(h) if sweep%2==0 else range(h-1,-1,-1)):
            for x in (range(w) if (sweep+y)%2==0 else range(w-1,-1,-1)):
                if not movable[y,x]:
                    continue
                old=int(b[y,x]); d=1-2*old; grad=gp[y,x]
                cost=2*d*grad+center
                best=cost; other=None
                for dy,dx,penalty in neighbors:
                    yy,xx=y+dy,x+dx
                    if 0<=yy<h and 0<=xx<w and movable[yy,xx] and b[yy,xx]!=old:
                        e=2*d*(grad-gp[yy,xx])+penalty
                        if e<best:
                            best=e;other=(yy,xx)
                if best>=-1e-12:
                    continue
                b[y,x]=1-old
                acc[y:y+2*r+1,x:x+2*r+1]+=d*k
                if other is not None:
                    yy,xx=other
                    b[yy,xx]=old
                    acc[yy:yy+2*r+1,xx:xx+2*r+1]-=d*k
                changes+=1
        if not changes:
            break
    return b

def convert(g,method,passes=6):
    if method=="dbs": return dbs(g,passes)
    if method in ("stucki","floyd"): return diffuse(g,method)
    return (g>=0.5).astype(np.uint8)

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("input",type=Path)
    p.add_argument("output",nargs="?",type=Path,default=Path("lockscreen.bmp"))
    p.add_argument("--method",choices=("dbs","stucki","floyd","threshold"),default="dbs")
    p.add_argument("--passes",type=int,choices=range(1,13),default=6)
    p.add_argument("--threshold",action="store_true",help="legacy alias for --method threshold")
    framing=p.add_mutually_exclusive_group()
    framing.add_argument("--window",dest="window",action="store_true",help="fit to visible art region (default)")
    framing.add_argument("--full",dest="window",action="store_false",help="fit to full screen; text panels cover part of image")
    p.set_defaults(window=True)
    p.add_argument("--contain",action="store_true",help="preserve entire image, with white margins")
    a=p.parse_args()
    g=prepare(a.input,a.window,a.contain)
    b=convert(g,"threshold" if a.threshold else a.method,a.passes)
    im=Image.fromarray(b*255).convert("1",dither=Image.Dither.NONE)
    if a.window:
        canvas=Image.new("1",SIZE,1);canvas.paste(im,(0,WINDOW_Y));im=canvas
    im.save(a.output,format="BMP")
    if a.output.stat().st_size!=10302:
        raise RuntimeError("Unexpected BMP encoding")
    print(f"{a.output}: 240x320, 1-bit BMP; {a.method if not a.threshold else 'threshold'}")
if __name__=="__main__":
    main()

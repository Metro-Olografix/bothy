"""Offline regression for the local Bothy wallpaper converter (Pillow + NumPy)."""
import importlib.util
import tempfile
from pathlib import Path
import numpy as np
from PIL import Image

script=Path(__file__).resolve().parents[1]/"scripts/lockscreen-wallpaper.py"
spec=importlib.util.spec_from_file_location("wallpaper",script)
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)

def run():
    y,x=np.mgrid[:141,:240]
    g=np.clip((x/239)*.85+(y/140)*.15,0,1)
    g[10:30,10:65]=.25;g[40:60,10:65]=.5;g[70:90,10:65]=.75
    g[(x-150)**2+(y-55)**2<26**2]=.12
    g[0:5,:]=1;g[-5:,:]=0
    floyd=m.diffuse(g,"floyd")
    stucki=m.diffuse(g,"stucki")
    dbs=m.dbs(g)
    for name,b in (("Floyd",floyd),("Stucki",stucki),("DBS",dbs)):
        assert np.all(b[g==0]==0) and np.all(b[g==1]==1)
        assert abs(b.mean()-g.mean())<.005
        print(name,"perceptual MSE",m.energy(g,b),"mean tone error",abs(g.mean()-b.mean()))
    assert np.array_equal(dbs,m.dbs(g))
    assert m.energy(g,dbs)<min(m.energy(g,floyd),m.energy(g,stucki))
    for value in (0,1):
        flat=np.full((17,23),value,dtype=float)
        assert np.array_equal(m.dbs(flat),flat)
    with tempfile.TemporaryDirectory() as tmp:
        f=Path(tmp)/"transparent.png"
        Image.new("RGBA",(17,19),(0,0,0,0)).save(f)
        assert np.all(m.prepare(f,True,True)==1)
    print("PASS: deterministic DBS, energy improvement, tone, endpoints, transparency")

if __name__=="__main__":
    run()

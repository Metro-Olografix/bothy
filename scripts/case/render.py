"""Render one STL from 8 viewpoints. Usage: python3 render.py part.stl out.png"""
import sys, trimesh, numpy as np, matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from mpl_toolkits.mplot3d.art3d import Poly3DCollection
f, out = sys.argv[1], sys.argv[2]
m = trimesh.load(f); m.apply_translation(-m.bounds.mean(axis=0))
views = [("top",90,-90),("bottom",-90,-90),("front",0,-90),("back",0,90),("left",0,180),("right",0,0),("iso1",30,-60),("iso2",-30,120)]
fig = plt.figure(figsize=(20,10))
light = np.array([0.3,-0.5,0.8]); light /= np.linalg.norm(light)
shade = np.clip(m.face_normals @ light, 0, 1)*0.7 + 0.25
for i,(name,el,az) in enumerate(views):
    ax = fig.add_subplot(2,4,i+1,projection="3d")
    ax.add_collection3d(Poly3DCollection(m.vertices[m.faces], facecolors=np.c_[shade,shade,shade], linewidths=0))
    lim = m.extents.max()/2
    ax.set_xlim(-lim,lim); ax.set_ylim(-lim,lim); ax.set_zlim(-lim,lim); ax.set_box_aspect((1,1,1))
    ax.view_init(elev=el, azim=az); ax.set_title(name); ax.axis("off")
plt.tight_layout(); plt.savefig(out, dpi=70)

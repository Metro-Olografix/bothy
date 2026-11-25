"""Ray-cast the 4 outer sides of the assembled case; colour = depth to first hit (yellow = through-opening).
Usage: python3 sides.py <case_dir> out.png [rear-cover-max.stl|rear-cover.stl]
Needs: pip install trimesh numpy matplotlib rtree embreex"""
import sys, trimesh, numpy as np, matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
d, out = sys.argv[1], sys.argv[2]; rear = sys.argv[3] if len(sys.argv) > 3 else "rear-cover-max.stl"
m = trimesh.util.concatenate([trimesh.load(f"{d}/{p}") for p in ["surface-covre.stl","middle-bezel.stl",rear,"key.stl"]])
try:
    from trimesh.ray.ray_pyembree import RayMeshIntersector; R = RayMeshIntersector(m)
except Exception:
    R = m.ray
(x0,y0,z0),(x1,y1,z1) = m.bounds; st = 0.3
specs = [("long side +Z", np.arange(x0,x1,st), lambda a,b:(a,b,z1+5), (0,0,-1)),
         ("long side -Z", np.arange(x0,x1,st), lambda a,b:(a,b,z0-5), (0,0,1)),
         ("short side +X", np.arange(z0,z1,st), lambda a,b:(x1+5,b,a), (-1,0,0)),
         ("short side -X", np.arange(z0,z1,st), lambda a,b:(x0-5,b,a), (1,0,0))]
B = np.arange(y0,y1,st)
fig, axes = plt.subplots(4,1, figsize=(18,14))
for ax,(name,A,orig,dirn) in zip(axes,specs):
    O = np.array([orig(a,b) for b in B for a in A], float); D = np.tile(np.array(dirn,float),(len(O),1))
    loc, idx, _ = R.intersects_location(O, D, multiple_hits=False)
    depth = np.full(len(O), np.nan); depth[idx] = np.linalg.norm(loc - O[idx], axis=1) - 5
    im = ax.imshow(np.clip(depth.reshape(len(B),len(A)),0,8), origin="lower", extent=[A[0],A[-1],B[0],B[-1]], cmap="viridis", aspect="equal")
    ax.set_title(name + " (depth mm; yellow/white = opening)"); plt.colorbar(im, ax=ax, fraction=0.02)
plt.tight_layout(); plt.savefig(out, dpi=60)

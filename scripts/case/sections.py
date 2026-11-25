"""Cross-sections (plane normal = Y, the thickness axis) at 20/40/60/80 % of each part's height.
Usage: python3 sections.py part1.stl [part2.stl ...] out.png"""
import sys, trimesh, matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
files, out = sys.argv[1:-1], sys.argv[-1]
fig, axes = plt.subplots(len(files), 4, figsize=(24, 4.2*len(files)), squeeze=False)
for r,f in enumerate(files):
    m = trimesh.load(f); lo, hi = m.bounds[0][1], m.bounds[1][1]
    for c,t in enumerate([0.2,0.4,0.6,0.8]):
        y = lo + (hi-lo)*t
        s = m.section(plane_origin=[0,y,0], plane_normal=[0,1,0]); ax = axes[r][c]
        if s is not None:
            for e in s.discrete: ax.plot(e[:,0], e[:,2], 'k-', lw=0.6)
        ax.set_aspect('equal'); ax.set_title(f"{f} y={y:.1f}"); ax.grid(alpha=.3)
plt.tight_layout(); plt.savefig(out, dpi=60)

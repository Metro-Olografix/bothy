#!/usr/bin/env python3
# Walk the pages of the apps in the headless simulator and print how far each one overflows the screen
# (BOTHY_UI_AUDIT in src/ui/App.cpp). Pages must fit without scrolling (owner, 2026-12-09); lists may scroll.
#   cmake --build sim/build -j && python3 sim/audit-pages.py settings mesh contacts messages phone
import subprocess, sys, itertools, os
SIM="./sim/build/bothy_sim"
def run(app, path, extra=()):
    ev=[f"300:open={app}"]; t=800
    for idx in path:
        for _ in range(idx):
            ev.append(f"{t}:key=down"); t+=150
        ev.append(f"{t}:key=enter"); t+=500
    cmd=[SIM,"--headless","--instant","--no-lock","--run-ms",str(t+6000),"--snap-dir","/tmp/snaps-audit"]+list(extra)
    for e in ev: cmd+=["--event",e]
    env=dict(os.environ, BOTHY_UI_AUDIT="1", SDL_VIDEODRIVER="offscreen")
    out=subprocess.run(cmd,capture_output=True,text=True,env=env).stdout
    return [l for l in out.splitlines() if l.startswith("[audit]")]
os.makedirs("/tmp/snaps-audit",exist_ok=True)
seen={}
def walk(app, path, depth):
    lines=run(app,path)
    if len(lines) < len(path)+1: return False   # the last Enter opened no page
    last=lines[len(path)]
    key=(app,last.split(":")[0])
    if key in seen: return True
    seen[key]=(path,last)
    print(app, path, last, flush=True)
    if depth<3:
        for i in range(0,10):
            if not walk(app, path+[i], depth+1) and i>0 and not run(app,path+[i]): break
    return True
for app in sys.argv[1:]: walk(app, [], 0)

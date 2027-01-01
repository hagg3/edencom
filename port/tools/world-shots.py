#!/usr/bin/env python3
"""Take framed screenshots inside a saved world, without touching the player's own saves.

  world-shots.py SHOTLIST.json [--only=WORLD_ID ...] [--out=DIR] [--worlds=DIR] [--jobs=N] [--window=WxH]

SHOTLIST.json is a list of worlds:
  {"id": "1331939814", "name": "Super Mario 64 Castle by Boa49", "shots": [
     {"name": "castle", "at": [x, y, z], "look": [yaw, pitch], "time": 0.25,
      "weather": "clear", "hud": false, "cmds": ["key g"], "settle": 200}]}
"at" is Vector order (y up); yaw 0 looks along +x, 90 along +z. "time" is the console's clock (0 dawn, 0.25 noon,
0.5 dusk, 0.75 midnight). "hud" keeps the HUD in the picture. "cmds" are extra --live-cmds lines run just before the
picture. "set" (per world) adds settings, e.g. {"small_blocks": 1}, "args" command-line flags, e.g. ["--lamp-light=newdawn"]. "build" (per world) is a
command, run from the repo root, whose output is fed in first; "new": true makes the world ("name": "flat:NAME")
instead of opening a file.
The world file is DIR/<id>/<id>.gz (as downloaded; unpacked only into the scratch folder), .eden or .emod. Each world gets a scratch docs folder and its own game process,
muted; pictures land in DIR/<id>-<shot>.bmp. The scratch folder always goes, the log and feed unless a picture is missing. macOS/Linux with a built native/build/eden_native.
"""
import gzip, json, os, shutil, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STALL = 45
BIN = os.path.join(ROOT, "native", "build", "eden_native")


def feed(world, out, imported):
    lines = ["open " + world["name"], "wait 240"]
    if imported:                                 # the "World converted" dialog (about the scratch copy only)
        lines += ["key escape", "wait 20"]
    lines += ["/timefreeze on", "key v", "wait 5", "key v", "wait 5"]
    if "build" in world:
        lines += ["tp " + " ".join(map(str, world["shots"][0]["at"])), "wait 120"]
        lines += subprocess.check_output(world["build"], cwd=ROOT, text=True).splitlines() + ["wait 200"]
    for s in world["shots"]:
        x, y, z = s["at"]
        yaw, pitch = s["look"]
        pose = f"tp {x} {y} {z} {yaw} {pitch}"
        lines += [pose, f"/time {s.get('time', 0.25)}", f"/weather {s.get('weather', 'clear')}"]
        lines += [f"wait {s.get('settle', 200)}", pose, "wait 3"]
        lines += s.get("cmds", [])
        hide = not s.get("hud", False)
        if hide:
            lines += ["key f1", "wait 4"]
        lines += [f"shot {out}/{world['id']}-{s['name']}", "wait 3"]
        if hide:
            lines += ["key f1", "wait 4"]
        lines += s.get("after", [])
    return "\n".join(lines + ["quit", ""])


def run(world, worlds, out, window):
    docs = os.path.join(out, "docs-" + world["id"] + world.get("tag", ""))
    try:
        return shoot(world, worlds, out, window, docs)
    finally:
        shutil.rmtree(docs, ignore_errors=True)


def shoot(world, worlds, out, window, docs):
    window = world.get("window", window)
    shutil.rmtree(docs, ignore_errors=True)
    os.makedirs(docs)
    open(os.path.join(docs, ".migrated-from-documents"), "w").write("1")   # never pull in this machine's saves
    ext = ".emod"
    for ext in (".emod", ".eden", ".gz") if not world.get("new") else ():
        src = os.path.join(worlds, world["id"], world["id"] + ext)
        if os.path.exists(src):
            if ext == ".gz":
                with gzip.open(src) as i, open(os.path.join(docs, world["id"] + ".eden"), "wb") as o:
                    shutil.copyfileobj(i, o)
            else:
                shutil.copy(src, docs)
            break
    else:
        if not world.get("new"):
            return f"{world['id']}: no world file in {worlds}"
    live = os.path.join(out, world["id"] + world.get("tag", "") + "-feed.txt")
    open(live, "w").close()                      # the game tails from the end: lines go in once it says "tailing"
    sets = {"music": 0, "music_volume": 0, "ambience_volume": 0, "allow_fly": 1, "creatures": 1, "weather": 1, "day_night_cycle": 1, "render_radius": 8, **world.get("set", {})}
    env = dict(os.environ, SDL_AUDIO_DRIVER="dummy")
    log = os.path.join(out, world["id"] + world.get("tag", "") + ".log")
    t0 = time.time()
    pics = [f"{out}/{world['id']}-{s['name']}.bmp" for s in world["shots"]]
    for p in pics:
        if os.path.exists(p):
            os.remove(p)
    with open(log, "w") as f:
        p = subprocess.Popen([BIN, "--live-cmds=" + live, "--docs=" + docs, "--window=" + window]
                             + [f"--set={k}={v}" for k, v in sets.items()] + world.get("args", []),
                             env=env, stdout=f, stderr=subprocess.STDOUT)
        fed, seen, last = False, 0, time.time()
        try:
            while p.poll() is None:                  # give up after STALL s without a new picture
                time.sleep(0.25)
                if not fed and "[live] tailing" in open(log, errors="replace").read():
                    time.sleep(1)
                    open(live, "a").write(feed(world, out, ext != ".emod"))
                    fed, last = True, time.time()
                n = sum(map(os.path.exists, pics))
                if n > seen:
                    seen, last = n, time.time()
                if time.time() - last > STALL:
                    p.kill()
                    p.wait()
        finally:                                 # interrupted: leave no game running
            if p.poll() is None:
                p.kill()
                p.wait()
        rc = p.returncode
    got = sum(map(os.path.exists, pics))
    if got == len(pics):
        os.remove(log)  # (its "small refused" lines too: run with a missing picture to see them)
        os.remove(live)
    return f"{world['id']} {world['name']}: {got}/{len(world['shots'])} pictures, rc {rc}, {time.time() - t0:.0f} s"


def main():
    opt = {"out": ROOT + "/TESTERS/ws9/out", "worlds": ROOT + "/TESTERS/ws9/worlds", "jobs": "3", "window": "1920x1080"}
    only, lists = [], []
    for a in sys.argv[1:]:
        if a.startswith("--only="):
            only += a[7:].split(",")
        elif a.startswith("--") and "=" in a:
            k, v = a[2:].split("=", 1)
            opt[k] = v
        else:
            lists.append(a)
    if len(lists) != 1:
        sys.exit(__doc__)
    out = os.path.abspath(opt["out"])
    os.makedirs(out, exist_ok=True)
    todo = [w for w in json.load(open(lists[0])) if not only or w["id"] in only]
    with ThreadPoolExecutor(int(opt["jobs"])) as ex:
        res = list(ex.map(lambda w: run(w, os.path.abspath(opt["worlds"]), out, opt["window"]), todo))
    print("\n".join(res))


if __name__ == "__main__":
    main()

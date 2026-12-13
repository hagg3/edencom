#!/usr/bin/env python3
"""OPT.3: read a macOS `sample` report and rank where the main thread's busy time went.

  sample-top.py FILE.sample.txt [--root=SUBSTR] [--idle=SUBSTR,...] [--top=N] [--frame-ms=16.667]
                [--incl=NAME,...] [--kids] [--json]

The main thread's call tree is rebuilt from the report's indented "Call graph". Busy samples are those
under every top-most node whose name contains --root (default: the --perf-probe phase's frame,
`Phase::one`), minus every subtree whose name contains an --idle substring (default: the 60 fps pacer's
sleep, `SDL_DelayPrecise`). For each function: self samples (top of stack), the same charged to the deepest frame in eden_native
(so a driver call's time lands on the engine function that made it), and inclusive samples (a
recursive function counted once per stack). `ms/frame` = samples / all main-thread samples x --frame-ms,
which is the cost per frame when the run is paced at a fixed frame period (--perf-paced: 16.667 ms).
--incl lists functions whose inclusive share is printed whatever their rank (the engine's pass roots).
--kids adds the inclusive time of each direct callee of the root (where a pass's time goes, one level down).
Other threads: busy samples outside known wait leaves, summed per thread.
"""
import json
import re
import sys

LINE = re.compile(r"^(?P<lead>[\s+!:|]*?)(?P<n>\d+) (?P<name>.+?)(?:\s+\(in (?P<lib>[^)]+)\))?(?:\s+\+ [\d,.]+)?(?:\s+\[[^\]]*\])?\s*$")
BIN = "eden_native"
WAITS = ("__psynch_cvwait", "__semwait_signal", "mach_msg2_trap", "__workq_kernreturn", "kevent", "__select",
         "__ulock_wait", "__psynch_mutexwait", "read", "__recvfrom", "poll", "__wait4", "start_wqthread",
         "thread_start", "_pthread_start")


class Node:
    __slots__ = ("name", "lib", "n", "kids", "parent")

    def __init__(self, name, lib, n, parent):
        self.name, self.lib, self.n, self.kids, self.parent = name, lib, n, [], parent


def short(name):
    name = re.sub(r"\(anonymous namespace\)::", "", name)
    name = re.sub(r"\((?:[^()]|\([^()]*\))*\)\s*(const)?$", "", name)   # drop the argument list
    return name.strip()


def parse(path):
    """-> list of (thread title, root Node) from the Call graph section."""
    threads, stack, in_graph = [], [], False
    for raw in open(path, errors="replace"):
        line = raw.rstrip("\n")
        if line.startswith("Call graph:"):
            in_graph = True
            continue
        if not in_graph:
            continue
        if not line.strip():
            if threads:
                break
            continue
        if not line.startswith("    "):
            break
        body = line[4:]
        m = LINE.match(body)
        if not m:
            continue
        depth = len(m.group("lead"))
        n, name, lib = int(m.group("n")), m.group("name"), m.group("lib") or ""
        if depth == 0:
            root = Node(name, lib, n, None)
            threads.append((name, root))
            stack = [(0, root)]
            continue
        while stack and stack[-1][0] >= depth:
            stack.pop()
        parent = stack[-1][1]
        node = Node(name, lib, n, parent)
        parent.kids.append(node)
        stack.append((depth, node))
    return threads


def find_all(node, sub, out):
    """Every top-most node whose name contains sub (one function appears once per call-site offset)."""
    if sub in node.name:
        out.append(node)
        return out
    for k in node.kids:
        find_all(k, sub, out)
    return out


def walk_busy(node, idle, selfc, incl, engc, path, owner):
    """Busy samples under node. selfc: top of stack; engc: top of stack charged to the deepest frame of OUR
    binary (`owner`, the engine/port function whose call led into a library or the driver)."""
    if any(s in node.name for s in idle):
        return 0
    key = short(node.name)
    if node.lib == BIN:
        owner = key
    busy_kids = sum(walk_busy(k, idle, selfc, incl, engc, path + (key,), owner) for k in node.kids)
    idle_kids = sum(k.n for k in node.kids if any(s in k.name for s in idle))
    own = node.n - idle_kids
    self_n = own - busy_kids
    if self_n > 0:
        selfc[key] = selfc.get(key, 0) + self_n
        o = owner or key
        engc[o] = engc.get(o, 0) + self_n
    if key not in path:
        incl[key] = incl.get(key, 0) + own
    return own


def kids_busy(node, idle, acc):
    """Inclusive busy samples of each direct child of node, merged by name (call-site offsets collapse)."""
    for k in node.kids:
        if any(s in k.name for s in idle):
            continue
        idle_n = sum(g.n for g in k.kids if any(s in g.name for s in idle))
        key = short(k.name)
        acc[key] = acc.get(key, 0) + k.n - idle_n
    return acc


def other_busy(root):
    total = [0]

    def rec(node):
        kid_n = sum(k.n for k in node.kids)
        self_n = node.n - kid_n
        if self_n > 0 and not any(short(node.name).startswith(w) or short(node.name) == w for w in WAITS):
            total[0] += self_n
        for k in node.kids:
            rec(k)
    rec(root)
    return total[0]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    opt = dict(a[2:].split("=", 1) if "=" in a else (a[2:], "1") for a in sys.argv[1:] if a.startswith("--"))
    if not args:
        print(__doc__)
        return 2
    root_sub = opt.get("root", "Phase::one")
    idle = opt.get("idle", "SDL_DelayPrecise").split(",")
    top = int(opt.get("top", "10"))
    frame_ms = float(opt.get("frame-ms", "16.667"))
    want = [w for w in opt.get("incl", "").split(",") if w]
    threads = parse(args[0])
    if not threads:
        print("no call graph in %s (sample needs the task port: run outside a sandbox)" % args[0], file=sys.stderr)
        return 1
    main_t = next((t for t in threads if "Main Thread" in t[0]), threads[0])
    total = main_t[1].n
    roots = find_all(main_t[1], root_sub, [])
    if not roots:
        print("no node matching --root=%s" % root_sub, file=sys.stderr)
        return 1
    selfc, incl, engc = {}, {}, {}
    busy = sum(walk_busy(r, idle, selfc, incl, engc, (), None) for r in roots)
    ms = lambda c: c / total * frame_ms
    out = {"file": args[0], "main_samples": total, "busy_samples": busy, "busy_ms_per_frame": ms(busy),
           "top_self": [{"fn": f, "samples": c, "pct_busy": 100.0 * c / max(1, busy), "ms_per_frame": ms(c)}
                        for f, c in sorted(selfc.items(), key=lambda x: -x[1])[:top]],
           "top_engine": [{"fn": f, "samples": c, "pct_busy": 100.0 * c / max(1, busy), "ms_per_frame": ms(c)}
                          for f, c in sorted(engc.items(), key=lambda x: -x[1])[:top]],
           "incl": {w: {"samples": sum(c for f, c in incl.items() if w in f and f.endswith(w)),
                        } for w in want},
           "other_threads": [{"thread": t[0], "busy_samples": other_busy(t[1])} for t in threads if t is not main_t]}
    for w in want:
        c = out["incl"][w]["samples"]
        out["incl"][w].update(pct_busy=100.0 * c / max(1, busy), ms_per_frame=ms(c))
    if "kids" in opt:
        acc = {}
        for r in roots:
            kids_busy(r, idle, acc)
        out["kids"] = [{"fn": f, "samples": c, "pct_busy": 100.0 * c / max(1, busy), "ms_per_frame": ms(c)}
                       for f, c in sorted(acc.items(), key=lambda x: -x[1])[:top]]
    if "json" in opt:
        print(json.dumps(out))
        return 0
    print("main thread: %d samples, busy %d (%.1f%%) = %.2f ms/frame at %.2f ms frames" % (
        total, busy, 100.0 * busy / max(1, total), ms(busy), frame_ms))
    for title, key in (("engine function (self + the library/driver calls it made)", "top_engine"),
                       ("function (self, any binary)", "top_self")):
        print("\n| # | %s | samples | %% busy | ms/frame |\n|---|---|---|---|---|" % title)
        for i, r in enumerate(out[key], 1):
            print("| %d | `%s` | %d | %.1f | %.3f |" % (i, r["fn"][:110], r["samples"], r["pct_busy"], r["ms_per_frame"]))
    if "kids" in out:
        print("\n| # | direct callee of the root (inclusive) | samples | % busy | ms/frame |\n|---|---|---|---|---|")
        for i, r in enumerate(out["kids"], 1):
            print("| %d | `%s` | %d | %.1f | %.3f |" % (i, r["fn"][:110], r["samples"], r["pct_busy"], r["ms_per_frame"]))
    if want:
        print("\n| inclusive | samples | % busy | ms/frame |\n|---|---|---|---|")
        for w in want:
            r = out["incl"][w]
            print("| `%s` | %d | %.1f | %.3f |" % (w, r["samples"], r["pct_busy"], r["ms_per_frame"]))
    quiet = sum(t["busy_samples"] for t in out["other_threads"] if t["busy_samples"] < 0.005 * total)
    for t in out["other_threads"]:
        if t["busy_samples"] >= 0.005 * total:
            print("other thread %s: %d busy samples (%.1f%% of main's)" % (t["thread"][:60], t["busy_samples"],
                                                                         100.0 * t["busy_samples"] / max(1, total)))
    if quiet:
        print("other threads under 0.5%% each: %d busy samples together (%.1f%% of main's)" % (quiet, 100.0 * quiet / max(1, total)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""OPT.4: summarise a `--perf-scenario=tour|load` log: per segment frame percentiles, then the worst-frame table.
  perf-tour-table.py LOG [--worst=N]"""
import json
import sys

SEGS = ("load-cold", "load-warm1", "load-warm2", "play-settle", "teleport-centre", "still", "walk", "teleport-back", "fly",
        "teleport-spot", "edit", "save")
log = sys.argv[1]
nworst = int(sys.argv[2].split("=")[1]) if len(sys.argv) > 2 and sys.argv[2].startswith("--worst=") else 12
print("| segment | frames | p50 | p95 | p99 | max | mesh p99 / max | stream max | rebuilds (empty) | allocs/frame p50 / max | alloc KB/frame p50 / max |")
print("|---|---|---|---|---|---|---|---|---|---|---|")
worst = []
for line in open(log, errors="replace"):
    if not line.startswith("[eden-perf] "):
        continue
    kind, rest = line.split(" ", 2)[1:3] if line.count(" ") >= 2 else (None, None)
    body = line.split(" ", 2)[2] if line.count(" ") >= 2 else ""
    if kind in SEGS:
        d = json.loads(body)
        f, m = d["frame_ms"], d["mesh_ms"]
        a = d.get("main_allocs_per_frame")
        k = d.get("main_alloc_kb_per_frame")
        print("| %s | %d | %.2f | %.2f | %.2f | %.1f | %.2f / %.1f | %.2f | %d (%d) | %s | %s |" % (
            kind, d["frames"], f["p50"], f["p95"], f["p99"], f["max"], m["p99"], m["max"], d["stream_ms"]["max"],
            d["rebuilds"], d["rebuilds_empty"],
            "%.0f / %.0f" % (a["p50"], a["max"]) if a else "-", "%.0f / %.0f" % (k["p50"], k["max"]) if k else "-"))
    elif kind == "worst":
        worst.append(json.loads(body))
print()
print("| # | segment | frame | ms | cause | mesh | stream | light | dyn | update | render | present | rebuilds | allocs |")
print("|---|---|---|---|---|---|---|---|---|---|---|---|---|---|")
for w in worst[:nworst]:
    print("| %d | %s | %d | %.1f | %s | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %.1f | %d | %d |" % (
        w["rank"], w["tag"], w["k"], w["ms"], w["cause"], w["mesh"], w["stream"], w["light"], w["dynamics"], w["update"],
        w["render"], w["present"], w["rebuilds"], w["allocs"]))

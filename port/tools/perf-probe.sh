#!/usr/bin/env bash
# OPT.0: run `eden_native --perf-probe` at render distance 4, 9 and 16, headless and windowed, one fresh
# process and --docs each, muted, and print a markdown table of the phases. Logs: OUT/perf-r<R>-<mode>.log.
#   port/tools/perf-probe.sh OUT_DIR [extra eden_native args...]
# Env: BIN (default native/build/eden_native), RADII ("4 9 16"), MODES ("headless window"),
#      WINDOW (default 1280x800), REPS (default 1; >1 adds -<n> to each log name), TABLE_ONLY=1 (no runs:
#      reprint the table from OUT's logs).
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="${1:?usage: perf-probe.sh OUT_DIR [args...]}"; shift
mkdir -p "$out"; out="$(cd "$out" && pwd)"
bin="${BIN:-$root/native/build/eden_native}"
radii="${RADII:-4 9 16}"; modes="${MODES:-headless window}"; win="${WINDOW:-1280x800}"; reps="${REPS:-1}"
mute=(--set=music=0 --set=music_volume=0 --set=ambience_volume=0)
[ "${TABLE_ONLY:-0}" = 1 ] && reps=0
rep=0
while [ "$rep" -lt "$reps" ]; do   # not `seq 1 $reps`: BSD seq counts DOWN for 0
  rep=$((rep + 1))
  sfx=""; [ "$reps" -gt 1 ] && sfx="-$rep"
  for r in $radii; do
    for m in $modes; do
      docs="$out/docs-r$r-$m$sfx"; rm -rf "$docs"; mkdir -p "$docs"
      if [ "$m" = headless ]; then mflag=(--headless); else mflag=(--window="$win"); fi
      log="$out/perf-r$r-$m$sfx.log"
      echo "== radius $r $m$sfx -> $log" >&2
      SDL_AUDIO_DRIVER=dummy "$bin" --perf-probe --radius="$r" "${mflag[@]}" --docs="$docs" "${mute[@]}" "$@" >"$log" 2>&1 \
        || echo "   FAILED (rc $?), see $log" >&2
      rm -rf "$docs"
    done
  done
done
python3 -I - "$out" <<'EOF'
import json, sys, glob, os, re
rows = []
for f in sorted(glob.glob(os.path.join(sys.argv[1], "perf-r*.log"))):
    m = re.search(r"perf-r(\d+)-(\w+?)(-\d+)?\.log$", f)
    ph = {}
    for line in open(f, errors="replace"):
        if line.startswith("[eden-perf] "):
            _, name, js = line.rstrip("\n").split(" ", 2)
            ph[name] = json.loads(js)
    if "run" not in ph or "menu2" not in ph: print("| %s | incomplete |" % os.path.basename(f)); continue
    rows.append((int(m.group(1)), m.group(2), m.group(3) or "", ph))
rows.sort(key=lambda r: (r[1], r[0], r[2]))
print("| R | mode | z | paced | menu fp | load op ms | load fp | walk fp | OS peak | malloc walk | GL buf | GL tex | meshed / verts "
      "| idle p50/p95/p99/max | walk p50/p95/p99/max | walk mesh p99/max | walk stream p99/max | load mesh total/max | save max | menu2 fp |")
print("|" + "---|" * 20)
for r, mode, rep, p in rows:
    L, I, W, S = p["load"], p["idle"], p["walk"], p["save"]
    q = lambda d, k: "%.2f/%.2f/%.2f/%.1f" % (d[k]["p50"], d[k]["p95"], d[k]["p99"], d[k]["max"])
    print("| %d | %s%s | %d | %d | %.0f | %.0f | %.0f | %.0f | %.0f | %.0f | %.1f | %.1f | %d / %dk | %s | %s | %.2f/%.1f | %.2f/%.1f | %.0f/%.1f | %.1f | %.0f |" % (
        r, mode, rep, p["run"]["height"], p["run"]["paced"], p["menu"]["mem"]["footprint_mb"], L["op_ms"], L["mem"]["footprint_mb"], W["mem"]["footprint_mb"],
        p["menu2"]["mem"]["os_peak_mb"], W["mem"]["malloc_mb"], W["gl"]["buf_mb"], W["gl"]["tex_mb"],
        W["geometry"]["meshed"], (W["geometry"]["rt_vertices"] + W["geometry"]["rt_vertices2"]) // 1000,
        q(I, "frame_ms"), q(W, "frame_ms"), W["mesh_ms"]["p99"], W["mesh_ms"]["max"], W["stream_ms"]["p99"],
        W["stream_ms"]["max"], L["mesh_ms"]["total"], L["mesh_ms"]["max"], S["frame_ms"]["max"], p["menu2"]["mem"]["footprint_mb"]))
EOF

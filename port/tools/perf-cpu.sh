#!/usr/bin/env bash
# OPT.3: the CPU per frame of each play situation. For every scenario of `eden_native --perf-scenario=NAME`
# two fresh processes, paced at 60 fps (the player's case), windowed, muted, fresh --docs each:
#   1. a timing run (no sampler attached): OUT/<s>-r<R>.log, the `[eden-perf] <s> {json}` line;
#   2. a sampled run: macOS `sample` attached for DURATION-3 s once the timed phase starts (1 ms interval):
#      OUT/<s>-r<R>.sample.txt, ranked by port/tools/sample-top.py into OUT/<s>-r<R>.top.md.
# `sample` slows each frame it interrupts, so frame ms come from run 1 and only the shares from run 2.
# It needs the target's task port: run outside a sandbox (an empty "Call graph" means it was refused).
#   port/tools/perf-cpu.sh OUT_DIR [extra eden_native args...]
# Env: BIN (native/build/eden_native), SCENARIOS ("menu still walk fly edit lamps water fire pause"),
#      RADIUS (9), DURATION (15 s of timed frames), WINDOW (1280x800), HEADLESS=1 (null renderer instead of a window),
#      SAMPLE=0 (timing runs only), TABLE_ONLY=1 (no runs: reprint the summary from OUT's logs).
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="${1:?usage: perf-cpu.sh OUT_DIR [args...]}"; shift
mkdir -p "$out"; out="$(cd "$out" && pwd)"
bin="${BIN:-$root/native/build/eden_native}"
scen="${SCENARIOS:-menu still walk fly edit lamps water fire pause}"
r="${RADIUS:-9}"; secs="${DURATION:-15}"   # not SECONDS: bash owns that name
win="${WINDOW:-1280x800}"
mute=(--set=music=0 --set=music_volume=0 --set=ambience_volume=0)
if [ "${HEADLESS:-0}" = 1 ]; then disp=(--headless); tag="r$r-headless"; else disp=(--window="$win"); tag="r$r"; fi
incl="World::update,World::renderFrame,Terrain::update,Terrain::prepareAndLoadGeometry,TerrainChunk::rebuild2,Terrain::landColumn,light_syncLandedColumns,Liquids::update,Terrain::render,Terrain::render2,TerrainChunk::render,RenderModels,UpdateModels,Hud::render,Hud::update,eden_native_gl_present,harness::pump_events"

run_one() {   # $1 scenario, $2 log, $3 sample file or ""
  local s="$1" log="$2" smp="$3" docs="$out/docs-$1-$tag"; shift 3
  rm -rf "${docs:?}"; mkdir -p "$docs"
  SDL_AUDIO_DRIVER=dummy "$bin" --perf-scenario="$s" --perf-seconds="$secs" --perf-paced --radius="$r" "${disp[@]}" \
    --docs="$docs" "${mute[@]}" "$@" >"$log" 2>&1 &
  local pid=$!
  if [ -n "$smp" ]; then
    local k=0
    until grep -q "^\[eden-perf\] scenario $s pid=" "$log" 2>/dev/null; do
      sleep 0.1; k=$((k + 1))
      if [ "$k" -gt 600 ] || ! kill -0 "$pid" 2>/dev/null; then echo "   no scenario line in $log" >&2; break; fi
    done
    kill -0 "$pid" 2>/dev/null && sample "$pid" "$((secs - 3))" 1 -mayDie -file "$smp" >/dev/null 2>&1 || true
  fi
  wait "$pid" || echo "   FAILED (rc $?), see $log" >&2
  rm -rf "${docs:?}"
}

if [ "${TABLE_ONLY:-0}" != 1 ]; then
  for s in $scen; do
    echo "== $s $tag (timing) -> $out/$s-$tag.log" >&2
    run_one "$s" "$out/$s-$tag.log" "" "$@"
    if [ "${SAMPLE:-1}" = 1 ]; then
      echo "== $s $tag (sampled)" >&2
      run_one "$s" "$out/$s-$tag-sampled.log" "$out/$s-$tag.sample.txt" "$@"
      python3 -I "$root/port/tools/sample-top.py" "$out/$s-$tag.sample.txt" --incl="$incl" >"$out/$s-$tag.top.md" || true
    fi
  done
fi

python3 -I - "$out" <<'EOF'
import glob, json, os, re, sys
print("| scenario | R | frames | frame p50 / p95 / p99 / max ms | action p50 / max | update | mesh | stream | light | dynamics | render | hud | present | draws all / chunks / tchunks / objects / hud |")
print("|" + "---|" * 14)
for f in sorted(glob.glob(os.path.join(sys.argv[1], "*-r*.log"))):
    if f.endswith("-sampled.log"): continue
    m = re.search(r"/([a-z]+)-(r\d+(?:-headless)?)\.log$", f)
    if not m: continue
    s = m.group(1); ph = None
    for line in open(f, errors="replace"):
        if line.startswith("[eden-perf] %s {" % s): ph = json.loads(line.split(" ", 2)[2])
    if not ph: print("| %s | %s | incomplete |" % (s, m.group(2))); continue
    p, q = ph["pass_mean_ms"], ph["frame_ms"]
    a = ph.get("action_frame_ms")
    d = ph["pass_draws_mean"]
    print("| %s | %s | %d | %.2f / %.2f / %.2f / %.1f | %s | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.0f / %.0f / %.0f / %.0f / %.0f |" % (
        s, m.group(2), ph["frames"], q["p50"], q["p95"], q["p99"], q["max"],
        "%.2f / %.1f" % (a["p50"], a["max"]) if a else "-", p["update"], p["u_mesh"], p["u_stream"], p["u_light"],
        p["u_terrain"], p["render"], p["r_hud"], p["present"], ph["draws_mean"], d["r_chunks"], d["r_tchunks"], d["r_objects"], d["r_hud"]))
EOF

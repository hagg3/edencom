#!/usr/bin/env bash
# gates.sh — THE gate list (QA.16, audit A5-04/05/10/11). Every CI job that runs the native binary's
# selftests takes its list from the table at the bottom of this file; native.yml has no copy of it.
#
#   gates.sh <job>          run the job's gates (from native/; B = the binary, set by the caller or guessed)
#   gates.sh --list <job>   print what <job> would run, in order (diff it in a PR)
#   gates.sh --jobs         the job names
#
# Jobs: linux windows macos sanitize tsan android.   `android` drives the debug APK installed on a running emulator
# (android-emulator.sh installs it and copies the fixtures in first); its rows are their own section.   Environment:
#   B           the binary (default ./build/eden_native[.exe])
#   PY          python (default python3; windows: python)
#   GATE_JOBS   how many `pgate`/`pmutant` rows run at once (default 1 = serial; CI sets 3)
#   GATE_FAILFAST=1   stop at the first red gate (default: run them all, list the red ones at the end)
#   GATE_ONLY   a regex: run only the rows whose name matches it (`GATE_ONLY='stage1|linkcheck'`); the tier-T0/T1
#               loop for a change that touches one area. CI never sets it.
#   GATE_RETRY  how many times a SDL-timing row (touch, gamepad) is re-run after a red (default 1); every retry is
#               logged as `::warning::` and listed at the end, so a real flake is visible, not hidden.
#
# ROW FORMS (platform spec = comma list of job names; `all` = linux,windows,macos,
# `every` = all + sanitize; a `-name` removes one):
#   gate    <name> <platforms> <cmd…>             run through run_gate (log gate-<name>.log, backtrace on a crash)
#   pgate   <name> <platforms> <cmd…>             same, but may run in parallel with its neighbours
#   mutant  <name> <platforms> <regex> <cmd…>     run_mutant: must exit 1, print `mutation: <suffix>` and a FAIL line matching <regex>
#   pmutant …                                     parallel mutant
# `@DOCS@` in a command is replaced by a fresh empty directory gate-docs/<slug of the name> (every run
# gets its own --docs: --stage1 creates-or-LOADS a world by name).
# A non-parallel row first waits for the queued parallel ones, so a row that reads an earlier row's log
# (check-content-dump.py reads gate-content-dump.log) is a plain `gate`. Rows that measure time (background,
# audio, net, mp), bind ports, or are heavy (radius 16, leak probe) are never parallel.
#
# Every `--*-selftest` mode main.cpp parses must be a row here or a `# MANUAL:` line below:
# check-gate-coverage.py (a gate itself) fails otherwise.

[ -f CMakeLists.txt ] && [ -d ../Classes ] || { echo "gates.sh: run it from native/ (cd native && bash ../.github/scripts/gates.sh <job>)" >&2; exit 2; }
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SELF="$HERE/$(basename "${BASH_SOURCE[0]}")"
. "$HERE/run-gate.sh"

JOB=""; LIST=0; QUEUED=""
case "${1:-}" in
  --jobs)   echo "linux windows macos sanitize tsan android"; exit 0 ;;
  --list)   LIST=1; JOB="${2:-}" ;;
  --run-queued) QUEUED="$2"; JOB="${3:-}" ;;
  -*)       echo "usage: gates.sh [--list] <job> | --jobs" >&2; exit 2 ;;
  *)        JOB="${1:-}" ;;
esac
case "$JOB" in
  linux|windows|macos|sanitize|tsan|android) ;;
  *) echo "gates.sh: job must be one of: $(bash "$SELF" --jobs)" >&2; exit 2 ;;
esac
case "$JOB" in windows) : "${PY:=python}" ;; *) : "${PY:=python3}" ;; esac
case "$JOB" in
  windows) : "${B:=./build/eden_native.exe}" ;;
  android) : "${B:=$HERE/android-run.sh}" ;;
  *)       : "${B:=./build/eden_native}" ;;
esac
: "${GATE_JOBS:=1}"
: "${GATE_RETRY:=1}"
export B PY JOB GATE_JOBS

on() {   # on <spec>: does the current job match?
  local hit=1 t
  for t in $(printf '%s' "$1" | tr ',' ' '); do
    case "$t" in
      all)   case "$JOB" in linux|windows|macos) hit=0 ;; esac ;;
      every) case "$JOB" in linux|windows|macos|sanitize) hit=0 ;; esac ;;
      -*)    [ "${t#-}" = "$JOB" ] && hit=1 ;;
      *)     [ "$t" = "$JOB" ] && hit=0 ;;
    esac
  done
  return $hit
}

slug() { printf '%s' "$1" | tr -c 'A-Za-z0-9' '-'; }

FAILED=""
RETRIED=""
QDIR="gate-queue"
QN=0

# exec_gate gate|mutant <name> [<regex>] <cmd…>: make the docs dir, substitute @DOCS@, run.
exec_gate() {
  local kind="$1" name="$2" regex="" a d args=()
  shift 2
  [ "$kind" = mutant ] && { regex="$1"; shift; }
  d="$PWD/gate-docs/$(slug "$name")"
  for a in "$@"; do
    case "$a" in
      *@DOCS@*) rm -rf "$d"; mkdir -p "$d"; args+=("${a//@DOCS@/$d}") ;;
      *)        args+=("$a") ;;
    esac
  done
  if [ "$kind" = mutant ]; then run_mutant "$name" "$regex" "${args[@]}"; else run_gate "$name" "${args[@]}"; fi
}

# A gate that is a shell function (the broken-stock-pack refusal).
broken_stock_pack() {
  local d="$PWD/gate-docs/broken-bundle"
  rm -rf "$d"; mkdir -p "$d/packs/eden"
  cp ../port/tools/fixtures/content/packs/blocks/pack.json "$d/packs/eden/"
  if $B --content-dump --bundle="$d" > "$d/out.log" 2>&1; then
    echo "::error::a broken stock pack did not stop the boot"; cat "$d/out.log"; return 1; fi
  grep -q 'FATAL: the stock content pack did not load' "$d/out.log" || { cat "$d/out.log"; return 1; }
}
# FX-3: a non-ASCII Documents root, given both ways a player's path reaches the binary (argv for
# --base-selftest, the environment for --save-roundtrip). Windows is the leg that matters: without the
# UTF-8 manifest the CRT hands both over in the ANSI code page. The world must be written under the
# non-ASCII directory, survive the reload, and a second run must load it rather than create over it.
utf8_docs() {
  local d="$PWD/gate-docs/utf8-docs/$(printf 'caf\303\251-\344\270\226\347\225\214')" o="$PWD/gate-docs/utf8-docs.out" i a b
  rm -rf "$PWD/gate-docs/utf8-docs"; mkdir -p "$d"
  $B --base-selftest --docs="$d" > "$o" 2>&1 || { cat "$o"; echo "::error::--base-selftest failed under a non-ASCII --docs"; return 1; }
  for i in 1 2; do
    EDEN_DOCUMENTS="$d" $B --headless --save-roundtrip --world=utf8 > "$o" 2>&1 || { cat "$o"; echo "::error::--save-roundtrip run $i failed under a non-ASCII EDEN_DOCUMENTS"; return 1; }
    a=$(sed -n 's/^\[eden-stage1\] presave.checksum //p' "$o"); b=$(sed -n 's/^\[eden-stage1\] postload.checksum //p' "$o")
    if [ -z "$a" ] || [ "$a" != "$b" ] || grep -q 'save failed\|already exists' "$o"; then
      cat "$o"; echo "::error::run $i: the edit did not survive the reload under a non-ASCII EDEN_DOCUMENTS"; return 1; fi
  done
  ls "$d"/Worlds/*/world.emod > /dev/null 2>&1 || { ls -R "$PWD/gate-docs/utf8-docs"; echo "::error::no world.emod under the non-ASCII directory"; return 1; }
}
# --move-dump twice is byte-identical, and a changed ground friction changes it (a dump that cannot see that pins nothing).
move_dump() {
  local d="$PWD/gate-docs/move-dump" r pids="" rc=0
  rm -rf "$d"; mkdir -p "$d/a" "$d/b" "$d/friction"
  for r in a b friction; do
    if [ "$r" = friction ]; then set -- --move-mutate=friction; else set --; fi
    $B --move-dump="$d/$r.txt" "$@" --docs="$d/$r" > "$d/$r.log" 2>&1 &
    pids="$pids $!"
  done
  for r in $pids; do wait "$r" || rc=1; done
  grep -h '^\[eden-move\]' "$d"/*.log || true
  [ "$rc" = 0 ] || { tail -n 20 "$d"/*.log; echo "::error::a --move-dump run failed"; return 1; }
  cmp "$d/a.txt" "$d/b.txt" || { echo "::error::two --move-dump runs differ"; return 1; }
  grep -q 'mutation: friction' "$d/friction.log" || { echo "::error::the friction run did not change the friction"; return 1; }
  if cmp -s "$d/a.txt" "$d/friction.txt"; then echo "::error::--move-dump cannot see a changed friction"; return 1; fi
  echo "$(wc -l < "$d/a.txt") lines, twice the same; the friction run differs"
  rm -rf "$d"
}
# --save-fail-selftest must also print the player-invisible half.
save_fail_line() {
  grep -q '^emod: save failed: ' gate-save-fail-selftest.log || { echo "::error::--save-fail-selftest printed no 'emod: save failed:' line"; return 1; }
}

# Android: the app's own Documents, where android-emulator.sh puts the fixtures and the world Linux wrote.
: "${ADOCS:=/data/user/0/io.github.hagg3.emod.debug/files/Documents}"
# The app loads that world and must report the geometry Linux itself gets from it (ANDROID_WORLD_GEOM: a file).
# The checksum alone can't tell: a new world has it too, and --stage1 makes one when it finds none. So this runs
# before any other world exists, and afterwards the loose file must have moved into the only world folder.
: "${APP_LS:=adb shell run-as io.github.hagg3.emod.debug ls}"
android_crossload() {
  local want got rc=0
  "$B" --headless --stage1 --world=ci > gate-docs/android-crossload.out 2>&1 || rc=$?
  cat gate-docs/android-crossload.out
  [ "$rc" = 0 ] || return "$rc"
  want=$(cat "${ANDROID_WORLD_GEOM:?}")
  got=$(sed -n 's/.*"geom":"\([0-9a-f]*\)".*/\1/p' gate-docs/android-crossload.out | head -1)
  echo "linux wrote it as $want; android read it as $got"
  [ -n "$got" ] && [ "$want" = "$got" ] || { echo "crossload FAIL: android read Linux's world as '$got', linux reads it as '$want'"; return 1; }
  local loose worlds
  loose=$($APP_LS "$ADOCS" < /dev/null | grep -c 'world-linux')
  worlds=$($APP_LS "$ADOCS/Worlds" < /dev/null | grep -c .)
  [ "$loose" = 0 ] && [ "$worlds" = 1 ] || { echo "crossload FAIL: Linux's world was not the one loaded ($worlds world folder(s), $loose loose file(s))"; return 1; }
}
# Rows whose verdict is a line in an earlier row's log as well as its exit code.
android_p1() {
  local n
  n=$(grep -c 'eden-p1. tick' gate-android-p1.log)
  [ "$n" -ge 3 ] || { echo "::error::$n engine ticks, not 3"; return 1; }
}
android_es3() {   # the emulator must really give ES 3.0, or the smoke row proves nothing about the shaders
  grep -E 'eden-smoke. (GL_VERSION|GL_RENDERER|world frame|centre)' gate-android-smoke.log
  grep -q 'eden-smoke. GL_VERSION  OpenGL ES 3' gate-android-smoke.log || { echo "::error::not an OpenGL ES 3 context"; return 1; }
}
# A known fault: the row stays green only if the run failed for that and nothing else. Every use names what retires it.
android_known() {   # android_known <regex of the known FAIL line> <cmd…>
  local known="$1" out=gate-docs/android-known.out rc=0
  shift
  "$@" > "$out" 2>&1 || rc=$?
  cat "$out"
  [ "$rc" = 1 ] || return "$rc"
  grep -E ' FAIL( |$)' "$out" | grep -Eq "$known" || return 1
  ! grep -E ' FAIL( |$)' "$out" | grep -Evq "$known" || return 1
  echo "::warning::known fault, not counted: $known" >&2
}
android_packs_ran() {   # the mode skips itself, and exits 0, when its fixture is missing
  grep -q 'eden-packs. ALL PASS' gate-android-packs.log || { echo "::error::--packs-selftest did not run"; return 1; }
}

if [ -n "$QUEUED" ]; then   # a queued row, run by xargs below: output to <file>.out, status to <file>.rc
  rc=0
  eval "exec_gate $(cat "$QUEUED")" > "$QUEUED.out" 2>&1 || rc=$?
  echo "$rc" > "$QUEUED.rc"
  exit 0
fi

flush() {   # run the queued parallel rows, then print their output in table order
  [ "$QN" -gt 0 ] || return 0
  ls "$QDIR"/*.cmd | xargs -P "$GATE_JOBS" -I{} bash "$SELF" --run-queued {} "$JOB"
  local f rc
  for f in "$QDIR"/*.cmd; do
    cat "$f.out"
    rc=$(cat "$f.rc" 2>/dev/null || echo 99)
    if [ "$rc" != 0 ]; then FAILED="$FAILED
  $(cut -c1-70 "$f" | head -n1)"; fi
  done
  rm -rf "$QDIR"; QN=0
}

row() {   # row <parallel 0|1> gate|mutant <name> <platforms> [<regex>] <cmd…>
  local par="$1" kind="$2" name="$3" plats="$4"
  shift 4
  on "$plats" || return 0
  if [ -n "${GATE_ONLY:-}" ] && ! printf '%s' "$name" | grep -Eq -- "$GATE_ONLY"; then return 0; fi
  if [ "$LIST" = 1 ]; then printf '%-7s%s %s\n' "$kind" "$([ "$par" = 1 ] && echo '[p]' || echo '   ')" "$name"; return 0; fi
  if [ "$par" = 1 ] && [ "$GATE_JOBS" -gt 1 ]; then
    mkdir -p "$QDIR"; QN=$((QN + 1))
    printf '%q ' "$kind" "$name" "$@" > "$(printf '%s/%04d.cmd' "$QDIR" "$QN")"
    return 0
  fi
  flush
  local tries=0 max=0
  case "$name" in "touch selftest"|"gamepad selftest"|"gamepad selftest touch") max="$GATE_RETRY" ;; esac
  until exec_gate "$kind" "$name" "$@"; do
    if [ "$tries" -lt "$max" ]; then
      tries=$((tries + 1)); RETRIED="$RETRIED
  $name"
      echo "::warning::gate '$name' failed; retry $tries of $max (SDL-timing row)"
      continue
    fi
    FAILED="$FAILED
  $name"
    if [ "${GATE_FAILFAST:-0}" = 1 ]; then echo "::error::gate '$name' failed (GATE_FAILFAST)"; exit 1; fi
    break
  done
}
gate()    { local n="$1" p="$2"; shift 2; row 0 gate   "$n" "$p" "$@"; }
pgate()   { local n="$1" p="$2"; shift 2; row 1 gate   "$n" "$p" "$@"; }
mutant()  { local n="$1" p="$2"; shift 2; row 0 mutant "$n" "$p" "$@"; }
pmutant() { local n="$1" p="$2"; shift 2; row 1 mutant "$n" "$p" "$@"; }

# ---------------------------------------------------------------------------------------------------
# MANUAL / EXTERNAL modes (parsed by check-gate-coverage.py; the reason is the text after the dash).
#   A MANUAL mode must NOT be a row; an EXTERNAL one is run by a native.yml step the table cannot express.
# MANUAL: --cmds-selftest — needs the gitignored 3-bit adder world (--world= --at); run on the Mac, see port/docs/harness-modes.md
# MANUAL: --convert-prompt-selftest — needs a 64z .eden fixture and --convert-answer=upgrade|keep|cancel; columnsToUpdate is zeroed since REL.3, so it could become a row
# MANUAL: --signs-selftest — needs a world with signs (--world= --at); run on the Mac
# MANUAL: --horizon-shot — needs a window (the horizon's look); run on the Mac
# MANUAL: --render-selftest-gl — needs a window (the GL leg of --render-selftest); run on the Mac
# MANUAL: --audio-bench — measurements, not a gate (no assertions): library decode, dr_mp3 stream cost, a real-time session's counters; port/docs/harness-modes.md
# EXTERNAL: --net-live-selftest — the real HTTP backend; informational step in native.yml (depends on remote servers)
# ---------------------------------------------------------------------------------------------------

if [ "$LIST" != 1 ]; then
  echo "gates: job=$JOB B=$B PY=$PY GATE_JOBS=$GATE_JOBS"
  mkdir -p gate-docs
fi

# ---- repository checks (no binary) -------------------------------------------------------------
# G.2b-0 (plan D14): the ObjC surface may only shrink; a converted file may not regain any.
gate "objc surface"       linux   $PY -I ../port/tools/objc-surface.py --check
gate "dead exports"       macos   $PY -I ../port/tools/dead-exports.py   # QA.21: no stripped eden_* export without a call site (relinks with -map; Mac only)
# LG.7: the shipped .edm creature models are exactly pod2edm.py's conversion of the .pod art.
gate "pod2edm check"      linux   $PY -I ../port/tools/pod2edm.py --check
# G.5b-7: no live GL call outside the renderer.   FT.4: no non-ASCII bytes in UI string literals.
gate "horizon asset"      linux   $PY -I ../port/tools/emod.py verify-horizon ../Eden.eden ../media/horizon/eden-4.png
gate "gl call gate"       linux   $PY -I ../port/tools/gl-call-gate.py
gate "ui string gate"     linux   $PY -I ../port/tools/ui-string-gate.py
# QA.26: the public reading set links only public files and leaks no /Users/ path.
gate "linkcheck"          linux   $PY -I ../.github/scripts/linkcheck.py
# WS.3: the project website builds; links, images, weight budget and the publish script's pages.yml hold.
gate "site check"         linux   $PY -I ../site/build.py --check
# QA.16: every --*-selftest main.cpp parses is a row here or a MANUAL line (A5-05).
gate "gate coverage"      linux   $PY -I ../.github/scripts/check-gate-coverage.py
# QA.16 (A5-11): docs/console-reference.md is what the binary prints (C.10).
gate "console reference"  linux   $PY ../port/tools/console-reference.py $B --check
# The offline .eden 64z <-> 256z converter (pure byte surgery, no engine).
gate "eden-convert test"  linux   node ../port/tools/eden-convert-test.js

# ---- boot and geometry -------------------------------------------------------------------------
gate "boot (--p1-gate)"   all  $B --p1-gate
# A FRESH --docs PER RUN: --stage1 creates-or-LOADS a world by name, so a 64z save left by the previous
# command is silently reused by the 256z one. H.2: --shadows=off pins the pair to Off whatever the
# setting's default becomes; the shadows leg asserts geom is unchanged and a pinned `full`.
gate "geometry 64z"       every   $B --headless --stage1 --shadows=off --docs=@DOCS@
gate "geometry 256z"      every   $B --headless --stage1 --shadows=off --height=256 --docs=@DOCS@
gate "stage1 checksums"   every   $PY ../.github/scripts/check-stage1.py gate-geometry-64z.log gate-geometry-256z.log
gate "geometry 64z shadows" all   $B --headless --stage1 --shadows=classic --docs=@DOCS@
gate "stage1 shadows"     all     $PY ../.github/scripts/check-stage1.py --shadows gate-geometry-64z-shadows.log

# ---- the deterministic selftests (parallel block) ----------------------------------------------
pgate "base selftest"     every   $B --base-selftest --docs=@DOCS@
pgate "registry selftest" every   $B --registry-selftest --docs=@DOCS@
pgate "json selftest"     every   $B --json-selftest
pgate "pack selftest"     every   $B --pack-selftest=../port/tools/fixtures/content/packs
pgate "packs selftest"    every   $B --packs-selftest --docs=@DOCS@
pgate "mods selftest"     every   $B --mods-selftest --docs=@DOCS@
pgate "hotbar selftest"   every   $B --hotbar-selftest --docs=@DOCS@
pgate "lua selftest"      every   $B --lua-selftest --docs=@DOCS@
pgate "folders selftest"  every   $B --headless --folders-selftest --docs=@DOCS@
pgate "emod selftest"     every   $B --emod-selftest --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# K.6-5a (C-4): compaction dropping reserved record types again must FAIL the reserved section.
pmutant "emod-dropunknown" all 'the newest record of each reserved type survives compaction' $B --emod-selftest --emod-quick --emod-mutate=dropunknown --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# FX-3: a new world created over an existing one (create() unchecked, first commit replaces) must FAIL.
pmutant "emod-createover" all 'create\(\) over an existing world is refused' $B --emod-selftest --emod-quick --emod-mutate=createover --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# FX-9: a failed first-commit rename that closes the store (every later save fails) must FAIL.
pmutant "emod-norenameretry" all 'and the store stays open on it' $B --emod-selftest --emod-quick --emod-mutate=norenameretry --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
pmutant "emod-stripalways" all 'Include is the source byte for byte' $B --emod-selftest --emod-quick --emod-mutate=stripalways --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# MB.1: compaction keeping only the newest SMALL_BLOCKS record (type 16 as a reserved type) must FAIL the small section.
pmutant "emod-smallnewest" all 'compaction keeps every column.s hosts' $B --emod-selftest --emod-quick --emod-mutate=smallnewest --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# MB.1: hosts written without the small-blocks flag compaction (the reader drops them) must FAIL.
pmutant "emod-smallnoflag" all 'the small-blocks flag compaction sets bit 1' $B --emod-selftest --emod-quick --emod-mutate=smallnoflag --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# An export that keeps the source's version and creature slots (Eden then reads and overwrites column bytes) must FAIL.
pmutant "export-sourceshape" all 'Eden finds exactly the source.s creatures' $B --emod-selftest --emod-quick --export-mutate=sourceshape --emod-fixtures=../port/tools/fixtures/emod --emod-work=@DOCS@
# MB.2/MB.3: small-block hosts in the engine, every `.eden` output writing them as air, and their meshing
# (port/src/harness/mode_smallblocks.cpp).
pgate "smallblocks selftest" every $B --smallblocks-selftest --emod-fixtures=../port/tools/fixtures/emod --docs=@DOCS@
# MB.2: a save that leaves SMALL_BLOCKS out of the column's batch, and an exporter that copies 80 verbatim, must FAIL.
pmutant "small-dropsmall" all 'save -> reload keeps every host.s cells' $B --smallblocks-selftest --emod-mutate=dropsmall --emod-fixtures=../port/tools/fixtures/emod --docs=@DOCS@
pmutant "small-keep80"    all 'no type byte in any output column is 80' $B --smallblocks-selftest --export-mutate=keep80 --emod-fixtures=../port/tools/fixtures/emod --docs=@DOCS@
# MB.3: the mesher's count pass missing a host face must drop the mesh (rule 7, FX-1 backstop).
pmutant "small-hostcount" all 'count and fill agree on every host mesh' $B --smallblocks-selftest --mesh-mutate=hostcount --emod-fixtures=../port/tools/fixtures/emod --docs=@DOCS@
# The map (Classes/MapScreen, MapTiles): its pictures from each source, map.cache, teleport.
pgate "map selftest"      every     $B --map-selftest --docs=@DOCS@
# BLD.8: a saved place that is never owed to the file must FAIL.
pmutant "map-forgetplaces" all "the places are in the world's file" $B --map-selftest --map-mutate=forgetplaces --docs=@DOCS@
# RD.7b: the horizon grid (Classes/Horizon): its sources, the save hook, and the same `.emod` bytes with it on.
pgate "horizon selftest"  every $B --horizon-selftest --docs=@DOCS@
pgate "classic selftest"  all $B --classic-selftest --docs=@DOCS@
pgate "look selftest"     every     $B --look-selftest --docs=@DOCS@
# Doors (Classes/Terrain doorIsOpen/doorBlocks/toggleDoor): the state, both collisions, a session.
pgate "door selftest"     every     $B --door-selftest --docs=@DOCS@
# Boxes of blocks (Classes/Region): read, write, turn, flip, against the engine's own geometry, mesh and light.
pgate "region selftest"   every     $B --region-selftest --docs=@DOCS@
# A write that moves lamps and re-lights nothing must FAIL.
pmutant "region-norelight" all "light and mesh are a fresh sweep's" $B --region-selftest --region-mutate=norelight --docs=@DOCS@
# An undo that writes over what was changed since must FAIL.
pmutant "region-clobber" all "an undo keeps the four cells changed by hand since" $B --region-selftest --region-mutate=clobber --docs=@DOCS@
# Prefabs whose blocks run in another order than VuencEdit's must FAIL its fixtures (a round trip would not notice).
pmutant "region-prefabaxes" all "every block, small block and column of a prefab is where VuencEdit puts it" $B --region-selftest --region-mutate=prefabaxes --docs=@DOCS@
# A write that ignores the shape of what it writes must FAIL: Cut would empty the box round an L.
pmutant "region-wholebox" all "Cut of an L leaves the notch as it was" $B --region-selftest --region-mutate=wholebox --docs=@DOCS@
# An undo that leaves the signs and command blocks a paste brought must FAIL.
pmutant "region-keepsigns" all "byte for byte what they were" $B --region-selftest --region-mutate=keepsigns --docs=@DOCS@
pgate "fly selftest"      every     $B --fly-selftest --docs=@DOCS@
pgate "recolor selftest"  all     $B --recolor-selftest --docs=@DOCS@
pgate "display selftest"  all     $B --display-selftest --docs=@DOCS@
pgate "ui selftest"       all $B --ui-selftest --docs=@DOCS@
pgate "convert64 selftest" all    $B --convert64-selftest --docs=@DOCS@
pgate "props selftest"    all     $B --props-selftest --docs=@DOCS@
pgate "camera selftest"   every     $B --camera-selftest --docs=@DOCS@
pgate "settings selftest" all     $B --settings-selftest --docs=@DOCS@
pgate "settings selftest low" all env EDEN_DEVICE_CLASS=mobile_low $B --settings-selftest --docs=@DOCS@
pgate "creature selftest" all     $B --creature-selftest --docs=@DOCS@   # hashes pinned for macOS arm64; structural elsewhere
pgate "render selftest"   all,sanitize $B --render-selftest --docs=@DOCS@
pgate "mp replay"         all     $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --docs=@DOCS@
# The orphans (A5-05), measured on the Mac 2026-11-13: all pass with no arguments, 0-14 s.
pgate "load-fail selftest" all    $B --load-fail-selftest --docs=@DOCS@
pgate "keybind selftest"  all     $B --keybind-selftest --docs=@DOCS@
pgate "fit selftest"      all     $B --fit-selftest --docs=@DOCS@
pgate "fit selftest iphone16" all $B --fit-selftest --device=iphone16 --docs=@DOCS@
pgate "fit selftest iphonese1" all $B --fit-selftest --device=iphonese1 --docs=@DOCS@
pgate "fit selftest ipadair2" all  $B --fit-selftest --device=ipadair2 --docs=@DOCS@
pmutant "fit-noreraster" all 'every label drawn after a monitor move is rastered at the new density' $B --fit-selftest --fit-mutate=noreraster --docs=@DOCS@   # UI.2
pgate "newblocks selftest" all    $B --newblocks-selftest --docs=@DOCS@
pgate "empty-bit selftest" all    $B --empty-bit-selftest --docs=@DOCS@
pgate "empty-bit selftest 256" every $B --empty-bit-selftest --height=256 --docs=@DOCS@   # OPT.F4: 256z is where chunks are lazy
# OPT.F4: an edit that writes a lazy chunk's shared air plane instead of allocating must FAIL (the save carries it into other bands).
pmutant "empty-noalloc"  all  'save -> reload puts the block in its own band only' $B --empty-bit-selftest --height=256 --empty-bit-mutate=noalloc --docs=@DOCS@
pgate "photo selftest"    all     $B --photo-selftest --docs=@DOCS@
pgate "trailer selftest"  all     $B --trailer-selftest --docs=@DOCS@
# Each --*-mutate puts one fixed bug back and must FAIL that check (run_mutant, QA.11).
pmutant "look-lastonly"   all  'step 0: the trace sees nothing lost'              $B --look-selftest --look-mutate=lastonly --docs=@DOCS@
pmutant "look-int"        all  'step 2: a 0\.3-point/frame drag turns every frame' $B --look-selftest --look-mutate=int --docs=@DOCS@
pmutant "look-enginepts"  all  'step 3: a 60-window-point swipe'                  $B --look-selftest --look-mutate=enginepts --docs=@DOCS@
pmutant "look-noflush"    all  'step 4: released mid-motion, the flush'           $B --look-selftest --look-mutate=noflush --docs=@DOCS@
pmutant "look-noslop"     all  'step 0: the trace counts 91 events'               $B --look-selftest --look-mutate=noslop --docs=@DOCS@
pmutant "look-noclear"    all  'step 6: a 40-point drag turns past the slop'      $B --look-selftest --look-mutate=noclear --docs=@DOCS@
pmutant "look-nodecay"    all  'step 7: glide on'                                 $B --look-selftest --look-mutate=nodecay --docs=@DOCS@
pmutant "look-unlatched"  all  'step 9: an out-and-back'                          $B --look-selftest --look-mutate=unlatched --docs=@DOCS@
pmutant "look-multi"      all  'step 8: a second world finger'                    $B --look-selftest --look-mutate=multi --docs=@DOCS@
pmutant "look-clearlatch" all  'step 8b: the look keeps turning'                  $B --look-selftest --look-mutate=clearlatch --docs=@DOCS@
# fly-move: the wall check, not the cruise one: under the mutation noclip cruises at Fly's speed, which rides the
# wall-clock frame EMA (97 b/s on a fast Mac, 58 on a CI runner, inside the NOCLIP_SPEED 60 tolerance).
pmutant "fly-move"        all  'noclip passes a wall Fly stops at'                $B --fly-selftest --fly-mutate=move --docs=@DOCS@
pmutant "lua-hook"        all  'a 300k-iteration loop is paused'                  $B --lua-selftest --lua-mutate=hook --docs=@DOCS@
pmutant "lua-sandbox"     all  'the sandbox: no io/os'                            $B --lua-selftest --lua-mutate=sandbox --docs=@DOCS@
pmutant "lua-loadearly"   all  '`load` fires exactly once'                         $B --lua-selftest --lua-mutate=loadearly --docs=@DOCS@
pmutant "lua-caperror"    all  'reaching the 64-coroutine cap'                    $B --lua-selftest --lua-mutate=caperror --docs=@DOCS@
pmutant "lua-usefilter"   all  '`use` .how=.fire.. on stone .no burn.'           $B --lua-selftest --lua-mutate=usefilter --docs=@DOCS@
pmutant "lua-signnocache" all  'SignRenderer shows a Lua-set sign'            $B --lua-selftest --lua-mutate=signnocache --docs=@DOCS@
pmutant "lua-storenotdirty" all 'save, reopen: every stored value is back exactly' $B --lua-selftest --lua-mutate=storenotdirty --docs=@DOCS@
pmutant "lua-dialognoqueue" all 'two packs asking in one frame' $B --lua-selftest --lua-mutate=dialognoqueue --docs=@DOCS@
pmutant "lua-dialognoclamp" all 'a 6000-byte dialog body' $B --lua-selftest --lua-mutate=dialognoclamp --docs=@DOCS@
pmutant "lua-nogen"       all  'a stale handle to a reused slot'                  $B --lua-selftest --lua-mutate=nogen --docs=@DOCS@
pmutant "lua-clipmem"     all  'clips count against the pack.s memory'          $B --lua-selftest --lua-mutate=clipmem --docs=@DOCS@
pmutant "lua-nonfinite"  all  'h:setvel raises for a NaN'                        $B --lua-selftest --lua-mutate=nonfinite --docs=@DOCS@
pmutant "lua-toastflood" all 'a second toast within 1 s returns false' $B --lua-selftest --lua-mutate=toastflood --docs=@DOCS@
pmutant "lua-leaveaftersave" all 'a `leave` handler.s block and eden.store key are in the exit save' $B --lua-selftest --lua-mutate=leaveaftersave --docs=@DOCS@
pmutant "ui-settingsinpack" all 'reinstalling the pack.s zip keeps its settings file' $B --ui-selftest --ui-mutate=settingsinpack --docs=@DOCS@
pmutant "mods-anyid"      all  'K\.8-3: a zip whose id is not'                     $B --mods-selftest --mods-mutate=anyid --docs=@DOCS@
pmutant "classic-tables"  all  '1\.x columns regenerate byte for byte'            $B --classic-selftest --classic-mutate=tables --docs=@DOCS@
pmutant "classic-trunc"   all  '1\.x columns regenerate byte for byte'            $B --classic-selftest --classic-mutate=trunc --docs=@DOCS@
pmutant "classic-noborder" all 'profile hash matches its pin'                     $B --classic-selftest --classic-mutate=noborder --docs=@DOCS@
pmutant "props-nogen"     all  'Change terrain appends a newer GENERATOR'         $B --props-selftest --props-mutate=nogen --docs=@DOCS@
pmutant "props-nolamp"    all  'picking New Dawn writes record 14'                $B --props-selftest --props-mutate=nolamp --docs=@DOCS@
pmutant "weather-lowatmo" all  'all Off: 600 frames draw only the stock'            $B --weather-selftest=off --weather-mutate=lowatmo --docs=@DOCS@
pmutant "evict-noceiling" all  'ceiling layer: blocks at y = H-1'                  $B --evict-selftest --evict-mutate=noceiling --docs=@DOCS@
pmutant "mp-noevictcommit" all 'leg 2: walking out and back'                      $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=noevictcommit --docs=@DOCS@
pmutant "mp-nolandhook"   all  'leg 1: the window equals'                         $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=nolandhook --docs=@DOCS@
pmutant "mp-noreconcile"  all  'leg 3: a refused edit'                            $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=noreconcile --docs=@DOCS@
pmutant "mp-quietend"     all  'leg 9b: a reply that stalls half way erases'        $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=quietend --docs=@DOCS@
pmutant "mp-stripanswer"  all  'leg 9c: a pushed strip is not the answer'           $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=stripanswer --docs=@DOCS@
pmutant "mp-signslost"    all  'leg 9e: a sign comes back with the block'           $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=signslost --docs=@DOCS@
pmutant "mp-staleedit"    all  'leg 10a: a reply on its way'                       $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=staleedit --docs=@DOCS@
pmutant "mp-rawwire"      all  'leg 12b: hostile chat stays readable'              $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-legs=join --mp-mutate=rawwire --docs=@DOCS@
pmutant "mp-blindhello"   all  'leg 11f: only a server that says'                 $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-legs=join --mp-mutate=blindhello --docs=@DOCS@
pmutant "mp-echo"         all  'leg 6: applying a peer'                           $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=echo --docs=@DOCS@
pmutant "mp-allow80"      all  'leg 6h: a peer.s or server.s type 80'             $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=allow80 --docs=@DOCS@
pmutant "mp-nopair"       all  'leg 6h: a server mine of a portal bottom'          $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=nopair --docs=@DOCS@
pmutant "mp-count80"      all  'leg 6h: a type-80 cell meshes'                     $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=count80 --docs=@DOCS@
pmutant "render-u16cap"    all  'FIX.2: a chunk past 65,536 vertices draws every face' $B --render-selftest --render-mutate=u16cap --docs=@DOCS@
pmutant "render-clipleak"  all  'invariants hold: pause menu [+] console'          $B --render-selftest --render-mutate=clipleak --docs=@DOCS@   # UI.23
pmutant "render-depthleak" all  'invariants hold: the horizon on'                 $B --render-selftest --render-mutate=depthleak --docs=@DOCS@   # RD.7c
pmutant "mp-loneportal"   all  'leg 6h: a portal top with no bottom'               $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-mutate=loneportal --docs=@DOCS@

# ---- content: the pinned stock dump, and the binary's own validator over the mod fixtures -----
gate "content dump"       every   $B --content-dump
gate "content check"      every   $PY ../.github/scripts/check-content-dump.py gate-content-dump.log
# K.2-4 mod packs, the Wonder Blocks pack, K.3 requires/conflicts: each must dump without a crash.
gate "content dump mods"  all     $B --content-dump --packs=../port/tools/fixtures/packs/emod_example
gate "content dump wonders" all   $B --content-dump --packs=../port/tools/fixtures/packs/wonders
gate "content dump resolve" all   $B --content-dump --packs=../port/tools/fixtures/content/mods-resolve
gate "content dump usable" all   $B --content-dump --packs=../port/tools/fixtures/content/mod-usable
gate "lua api stubs"      linux   $PY ../port/tools/check-lua-stubs.py $B ../docs/eden-api.lua
gate "check-pack"         linux   $PY ../port/tools/check-pack-gate.py $B ../port/tools/fixtures
# K.2-3: a broken or missing stock pack is fatal (exit 1), never a half-filled table.
gate "broken stock pack"  linux,macos broken_stock_pack
# K.1-4: a 256-high run adds Convert to 64z (the palette and flag survive the cut).
gate "registry selftest 256" linux $B --registry-selftest --height=256 --docs=@DOCS@

# ---- the serial gates: time, ports, SDL, or heavy ---------------------------------------------
gate "input selftest"     all     $B --input-selftest
# The movement oracle: the player and seven creatures, every tick (port/src/harness/mode_move.cpp). Three runs at once, so serial.
gate "move dump"          all     move_dump
gate "gamepad selftest"   all     $B --gamepad-selftest --docs=@DOCS@
# PAD.1: the touch profile (iOS), where the on-screen stick runs after the pad's.
gate "gamepad selftest touch" all $B --gamepad-selftest --touch-profile --docs=@DOCS@
# Stage 4.3: SDL finger events at the engine's own reported HUD rect (the translator is shared).
gate "touch selftest"     all     $B --touch-selftest
gate "audio selftest"     all     $B --audio-selftest
gate "convert64 crosscheck" linux,macos node ../port/tools/convert64-crosscheck.js $B @DOCS@
gate "background selftest" all    $B --background-selftest --world=bg --docs=@DOCS@
# QA.5: a save under RLIMIT_FSIZE is reported and loses nothing; the `emod: save failed:` line is the
# player-invisible half. Windows SKIPs the leg, so it is not a row there.
gate "save-fail selftest" linux,macos $B --save-fail-selftest --docs=@DOCS@
gate "save-fail line"     linux,macos save_fail_line
mutant "save-fail-exit"   linux,macos 'Save & Quit on a failed save stays in the world' $B --save-fail-selftest --save-fail-mutate=exit --docs=@DOCS@
mutant "save-fail-stream" linux,macos 'a walk does not stream over the unsaved column' $B --save-fail-selftest --save-fail-mutate=stream --docs=@DOCS@
mutant "save-fail-reopen" linux,macos 'Warp Home with the file unreadable plays on' $B --save-fail-selftest --save-fail-mutate=reopen --docs=@DOCS@
# ROADMAP 5.9: Get Worlds end to end over OFFLINE fixtures it writes itself.
gate "browser selftest"   all     $B --browser-selftest --docs=@DOCS@
gate "folders crash loop" all bash ../port/tools/folders-crash-gate.sh $B @DOCS@
gate "net selftest"       every   $B --net-selftest
gate "mp selftest"        every   $B --mp-selftest
gate "bundled map"        all,sanitize $B --bundled-map-selftest --bundled-emod=../Eden.emod
gate "evict selftest"     all,sanitize $B --evict-selftest --docs=@DOCS@
gate "ring light selftest" all    $B --ring-light-selftest --docs=@DOCS@
gate "light selftest"     all     $B --light-selftest --light-selfcheck --docs=@DOCS@
gate "evict selftest r16" all     $B --evict-selftest --radius=16 --docs=@DOCS@
gate "ring light selftest r16" all $B --ring-light-selftest --radius=16 --docs=@DOCS@
# LM.1: lamp light profiles. Bytes per profile, a live switch each way == a fresh load; the ring walk at New
# Dawn and at the cap (17); R=18 must break the 3x3/5x5 neighbourhood rebuild (Lighting.h LIGHT_RADIUS_MAX).
pgate "light modes selftest" all  $B --light-selftest=modes --docs=@DOCS@
pgate "ring light newdawn" all    $B --ring-light-selftest --lamp-light=newdawn --docs=@DOCS@
pgate "ring light r17"    all     $B --ring-light-selftest --lamp-light=newdawn --lamp-radius=17 --docs=@DOCS@
pmutant "light-r18" all 'the walked light equals a full sweep of the same window' $B --ring-light-selftest --light-mutate=r18 --docs=@DOCS@
gate "shadow selftest"    all     $B --shadow-selftest --docs=@DOCS@
gate "shadow selftest r16" all    $B --shadow-selftest --radius=16 --docs=@DOCS@
# C.1/C.2/QA.9: the command-block language as a console line, the Settings bridge, the day/night flip.
gate "console selftest"   every   $B --console-selftest --docs=@DOCS@
gate "weather selftest"   every   $B --weather-selftest --docs=@DOCS@
mutant "console-anchor"   all  'the anchor is the cell under the player.s feet'  $B --console-selftest --console-mutate=anchor --docs=@DOCS@
mutant "console-noreg"    all  'gate 3: every Settings row'                      $B --console-selftest --console-mutate=noreg --docs=@DOCS@
mutant "console-flipburst" all 'QA\.9 a night flip streams in'                   $B --console-selftest --console-mutate=flipburst --docs=@DOCS@
mutant "console-unbound"  all  'QA\.19 every settings value row is bound'         $B --console-selftest --console-mutate=unbound --docs=@DOCS@
mutant "audio-shared-layer" all  'lava plays on its own channel and the bed keeps playing' $B --audio-selftest --audio-mutate=shared-layer
mutant "background-audio" all  'WILL_ENTER_BACKGROUND ends all audio' $B --background-selftest --world=bg --docs=@DOCS@ --background-mutate=audio
mutant "background-reset" all  'a lost GL context: the app does not draw again' $B --background-selftest --world=bg --docs=@DOCS@ --background-mutate=reset
mutant "console-exprguard" all 'expr: precedence, unary'                         $B --console-selftest --console-mutate=exprguard --docs=@DOCS@
mutant "console-slice"    all  'budget: a script that never waits'                 $B --console-selftest --console-mutate=slice --docs=@DOCS@
mutant "console-noflag"   all  'QA\.20 every edit verb is refused'                 $B --console-selftest --console-mutate=noflag --docs=@DOCS@
# C.5 gate 6: --live-cmds drives legacy verbs and `/` console lines; output pinned.
gate "live-cmds gate"     all     ../port/tools/live-cmds-gate.sh $B @DOCS@
# MPR.5: a session load, then a hostile server, through real sockets and both threads.
gate "sanitize mp join"   sanitize $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-legs=join --docs=@DOCS@
# QA.2: worlds whose header spawn/home/yaw or a creature hold NaN/1e30/inf must load (the sanitize job
# creates ./hostile-venv first: emod.py needs zstandard).
gate "hostile worlds"     sanitize sh ../port/tools/hostile-world-gate.sh "$PWD/$B" @DOCS@ "$PWD/hostile-venv/bin/python3"
# The stage's leak obligation (Windows reports process commit charge in the live-bytes slot).
gate "leak probe (torture, same 64z)" all $B --leak-probe --docs=@DOCS@
# X.32: enter/leave cycles (weather on, the example pack toggled so the block atlases re-upload): R::'s texture
# ledger sees no stale destroy or use and the UI icon atlas keeps its name. Headless here; windowed (a Mac or a
# Windows desktop) it also reads the atlas back and runs the bind-cache leg, whose mutant is
# `--rejoin-mutate=elide` (needs a window, so not a row).
gate "rejoin selftest"    every   $B --headless --rejoin-selftest=4 --docs=@DOCS@
mutant "rejoin-doubledestroy" all 'cycle 1/2: no stale texture destroy or use'   $B --headless --rejoin-selftest=2 --rejoin-mutate=doubledestroy --docs=@DOCS@
gate "save round-trip"    every   $B --headless --save-roundtrip --world=ci --docs=@DOCS@
gate "utf8 docs"          all     utf8_docs

# ---- TSan (halt_on_error=1; the job exports TSAN_OPTIONS) --------------------------------------
gate "tsan stage1"        tsan    $B --headless --stage1 --shadows=off --docs=@DOCS@
gate "tsan leak probe 3"  tsan    $B --leak-probe=3 --docs=@DOCS@
gate "tsan evict selftest" tsan   $B --evict-selftest --docs=@DOCS@
gate "tsan smallblocks selftest" tsan $B --smallblocks-selftest --emod-fixtures=../port/tools/fixtures/emod --docs=@DOCS@
gate "tsan browser selftest" tsan $B --browser-selftest --docs=@DOCS@
gate "tsan mods selftest" tsan    $B --mods-selftest --docs=@DOCS@
gate "tsan net selftest"  tsan    $B --net-selftest
gate "tsan mp selftest"   tsan    $B --mp-selftest
# The real join, load and leave with both threads, then a hostile server (MPR.5). The whole --mp-replay takes 11 min here.
gate "tsan mp join"       tsan    $B --mp-replay=../port/tools/fixtures/mp/replay-1.lines --mp-legs=join --docs=@DOCS@

# ---- Android, on the emulator: what the iOS simulator leg of native.yml runs, plus the cross-load -----
# Serial (one app at a time). No --docs: the app's log stays in its own Documents, and each world has its own name.
gate "android crossload"      android android_crossload
gate "android p1"             android $B --p1-gate
gate "android p1 ticks"       android android_p1
gate "android stage1 64z"     android $B --headless --stage1 --shadows=off --world=and64
gate "android stage1 256z"    android env ANDROID_LIMIT=900 $B --headless --stage1 --shadows=off --height=256 --world=and256
gate "android stage1 sums"    android $PY ../.github/scripts/check-stage1.py gate-android-stage1-64z.log gate-android-stage1-256z.log
gate "android stage1 shadows" android $B --headless --stage1 --shadows=classic --world=and64s
gate "android shadows sum"    android $PY ../.github/scripts/check-stage1.py --shadows gate-android-stage1-shadows.log
gate "android content dump"   android $B --content-dump
gate "android content check"  android $PY ../.github/scripts/check-content-dump.py gate-android-content-dump.log
gate "android json"           android $B --json-selftest
gate "android pack"           android $B --pack-selftest=$ADOCS/content-packs
gate "android packs"          android $B --packs-selftest
gate "android packs ran"      android android_packs_ran
gate "android lua"            android $B --lua-selftest
gate "android classic"        android $B --classic-selftest --classic-fixture=$ADOCS/classic-fixture.bin.gz
gate "android console"        android $B --console-selftest --console-corpus=$ADOCS/cmds-corpus.txt --console-reference=$ADOCS/console-reference.md
# Known until MPR.16: on a small touch screen a flood of chat fills more than the feed's corner.
gate "android mp replay"      android android_known 'leg 12b: hostile chat' $B --mp-replay=$ADOCS/mp-replay-1.lines
gate "android smoke"          android $B --smoke --frames=90 --world=andsmoke
gate "android es3"            android android_es3
# Known until AND.6 hides the system bars, whose insets shrink the safe area. One pattern per CI image (API 30, 36),
# pinned to the rect and the count, so a new box outside it still fails.
gate "android touch"          android android_known 'safe rect 0,0 636x295 in 676x320; 1 outside: paintframe|safe rect 25,26 626x274 in 676x320; 8 outside: block' env ANDROID_LIMIT=1200 $B --touch-selftest --world=andtouch
gate "android background"     android $B --background-selftest --world=andbg
gate "android base"           android $B --base-selftest --docs=$ADOCS/base

flush
if [ "$LIST" = 1 ]; then exit 0; fi
[ -z "$RETRIED" ] || echo "::warning::$JOB: rows that needed a retry:$RETRIED"
if [ -n "$FAILED" ]; then
  echo "::error::$JOB: red gates:$FAILED"
  exit 1
fi
echo "gates: $JOB all green"

#!/usr/bin/env bash
# Install the debug APK on the running emulator (or a phone on adb), check that the app boots, and run the gates.
#   android-emulator.sh <apk> <output dir> <dir with world-linux.emod and .geom>
# Test modes run through android-run.sh; the table is gates.sh's `android` job.
set -euo pipefail
APK="$1"; OUT="$2"; LINUX="$(cd "$3" && pwd)"
PKG=io.github.hagg3.emod.debug
ACTIVITY="$PKG/io.github.hagg3.emod.EmodActivity"
DOCS=files/Documents
LOG="$DOCS/emod-last-run.log"
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$HERE/../.."
mkdir -p "$OUT"

app() { adb shell run-as "$PKG" "$@"; }

fail() {
  echo "::error::$1"
  app cat "$LOG" > "$OUT/failed.log" 2>/dev/null || true
  tail -40 "$OUT/failed.log" || true
  adb logcat -d > "$OUT/logcat.txt" || true
  adb logcat -d -b crash | tail -60 || true
  adb exec-out screencap -p > "$OUT/failed.png" || true
  exit 1
}

start() {   # a fresh process, as a player starts it
  adb shell am force-stop "$PKG"
  app rm -f "$LOG"
  adb shell "am start -W -n $ACTIVITY"
}

wait_for() {   # wait_for <seconds> <regex>: until the log has the line; fails early if the app dies
  local end=$((SECONDS + $1)) gone=0
  while [ $SECONDS -lt $end ]; do
    app cat "$LOG" > "$OUT/current.log" 2>/dev/null || true   # to a file: under pipefail `cat | grep -q` fails on a match
    if grep -qE "$2" "$OUT/current.log"; then rm "$OUT/current.log"; return 0; fi
    if adb shell pidof "$PKG" > /dev/null; then gone=0; else gone=$((gone + 1)); fi
    if [ $gone -ge 3 ]; then fail "the app died before it logged '$2'"; fi
    sleep 2
  done
  fail "no '$2' in the log after $1 s"
}

adb shell settings put global hide_error_dialogs 1   # another app's "isn't responding" box would take the focus
adb shell settings put secure immersive_mode_confirmations confirmed   # so would the first "Viewing full screen" hint
# A fresh emulator turns on its device profile's overlays some seconds after "boot completed", and Android makes every
# open activity again when that happens, which ends the app. Wait until the list has not changed for 20 s.
last=""; same=0
for _ in $(seq 60); do
  now="$(adb shell cmd overlay list)"
  if [ "$now" = "$last" ]; then same=$((same + 1)); else same=0; last="$now"; fi
  if [ $same -ge 10 ]; then break; fi
  sleep 2
done
adb logcat -G 16M
adb logcat -c || true
adb install -r "$APK"

echo "== first launch, as a player starts it"
start
wait_for 120 'context live'
sleep 20
adb shell pidof "$PKG" > /dev/null || fail "the app did not stay up"
adb exec-out screencap -p > "$OUT/first-launch.png"
python3 - "$OUT/first-launch.png" <<'PY' || fail "the first launch is not in landscape"
import struct, sys
w, h = struct.unpack(">II", open(sys.argv[1], "rb").read(24)[16:])
print(f"screen {w}x{h}")
sys.exit(w <= h)
PY
app cat "$LOG" | tr -d '\r' > "$OUT/first-launch.log"
grep 'context live' "$OUT/first-launch.log" | grep 'OpenGL ES 3' || fail "not an OpenGL ES 3 context"
adb logcat -d -s emod | tee "$OUT/bundle.txt"
grep -q 'bundle: installed' "$OUT/bundle.txt" || fail "the first launch did not unpack the assets"

# The fixtures the test modes read, and the world Linux wrote, into the app's Documents.
FIX="$(mktemp -d)"
cp -R "$REPO/port/tools/fixtures/content/packs" "$FIX/content-packs"
mkdir "$FIX/pack-fixtures"
cp -R "$REPO/port/tools/fixtures/packs/emod_example" "$FIX/pack-fixtures/"
cp "$REPO/port/tools/fixtures/classic/legacy-1315365413.bin.gz" "$FIX/classic-fixture.bin.gz"
cp "$REPO/port/tools/fixtures/cmds/corpus.txt" "$FIX/cmds-corpus.txt"
cp "$REPO/docs/console-reference.md" "$FIX/"
cp "$REPO/port/tools/fixtures/mp/replay-1.lines" "$FIX/mp-replay-1.lines"
cp "$REPO/port/tools/fixtures/mp/replay-1.expect" "$FIX/mp-replay-1.expect"
cp "$LINUX/world-linux.emod" "$FIX/"
tar -C "$FIX" -cf - . | adb shell -T run-as "$PKG" tar -xf - -C "$DOCS"   # not exec-in: it returns before the copy ends
app test -s "$DOCS/world-linux.emod" || fail "the fixtures did not reach the app"

# An emptied asset has to be replaced at the next launch: the engine refuses to start without this one.
app truncate -s 0 files/bundle/packs/eden/pack.json
gates=0
(cd "$REPO/native" && ANDROID_WORLD_GEOM="$LINUX/world-linux.geom" bash "$HERE/gates.sh" android) || gates=$?
cp "$REPO"/native/gate-*.log "$OUT/"
[ $gates = 0 ] || fail "gates.sh android: see the red rows above"
adb logcat -d -s emod > "$OUT/bundle.txt"
test "$(grep -c 'bundle: installed' "$OUT/bundle.txt")" = 2 || fail "expected two unpacks: the first launch and the repair"
grep -q 'bundle: current' "$OUT/bundle.txt" || fail "an intact bundle was unpacked again"

"$HERE/android-lifecycle.sh" "$OUT" || fail "leaving the app and coming back: see above"

app mkdir -p "$DOCS/shots"
ANDROID_LIMIT=1200 "$HERE/android-run.sh" "--shot=/data/user/0/$PKG/$DOCS/shots/shot" > "$OUT/shot.log" || fail "--shot: $(tail -3 "$OUT/shot.log")"
# Three of the tour's 120 screens: each is a 7 MB bitmap.
adb exec-out run-as "$PKG" tar -C "$DOCS" -cf - shots/shot-home.bmp shots/shot-menu-world.bmp shots/shot-hud.bmp | tar -xf - -C "$OUT"
test -s "$OUT/shots/shot-home.bmp" || fail "--shot wrote no home screen"
adb logcat -d > "$OUT/logcat.txt"
echo "ALL PASS"

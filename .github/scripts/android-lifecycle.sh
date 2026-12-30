#!/usr/bin/env bash
# Leaving the app and coming back, for real: every way Android ends or restarts it, with a world open and one unsaved
# block per case. Needs the debug APK on the running emulator, or on a phone on adb (unlocked).
#   android-lifecycle.sh <output dir>
# The engine is driven through --live-cmds; a block that is there after the next launch was saved.
set -euo pipefail
OUT="$1"
PKG=io.github.hagg3.emod.debug
ACTIVITY="$PKG/io.github.hagg3.emod.EmodActivity"
DOCS=files/Documents
LOG="$DOCS/emod-last-run.log"
LIVE="$DOCS/lifecycle.txt"
X=65540; Y=60; Z=65540   # above the ground at the default map's centre; case N marks (X+N, Y, Z) with block 3
mkdir -p "$OUT"

app() { adb shell run-as "$PKG" "$@" < /dev/null; }
pid() { adb shell pidof "$PKG" < /dev/null | tr -d '\r' || true; }
log() { app cat "$LOG" 2> /dev/null | tr -d '\r' || true; }
fail() {
  echo "::error::lifecycle, $CASE: $1"
  log | tail -40
  adb logcat -d -s emod SDL AndroidRuntime ActivityTaskManager < /dev/null | tail -60
  adb exec-out screencap -p < /dev/null > "$OUT/lifecycle-failed.png" || true
  exit 1
}
until_true() {   # until_true <seconds> <what> <command…>
  local end=$((SECONDS + $1)) what="$2"; shift 2
  while ! "$@"; do
    [ $SECONDS -lt $end ] || fail "no $what"
    sleep 0.5
  done
}
in_log() { grep -qE -- "$1" <<< "$(log)"; }
java_log() { grep -q -- "$1" <<< "$(adb logcat -d -s emod < /dev/null)"; }
gone() { [ -z "$(pid)" ]; }
replaced() { local p; p="$(pid)"; [ -n "$p" ] && [ "$p" != "$1" ]; }
tell() { adb shell "run-as $PKG sh -c 'echo \"$1\" >> $LIVE'" < /dev/null; }
echoed() { tell "say $1"; until_true 60 "answer to '$1'" in_log "^\[live\] $1\$"; }
home() { adb shell input keyevent KEYCODE_HOME < /dev/null; }
front() { adb shell am start -n "$ACTIVITY" < /dev/null > /dev/null; }
case_() { CASE="$1"; echo "== $CASE"; adb logcat -c < /dev/null || true; }

launch() {   # a fresh process with the live-command file; launch [more options]
  adb shell am force-stop "$PKG" < /dev/null
  app rm -f "$LOG" "$LIVE"
  adb shell "am start -W -n $ACTIVITY --es args '--live-cmds=/data/user/0/$PKG/$LIVE $*'" < /dev/null > /dev/null
  until_true 60 "engine start" in_log '^\[live\] tailing'
}
enter() { tell "open lifecycle"; tell "tp $X 70 $Z"; tell "wait 30"; echoed "in-$1"; }
mark() { tell "set $((X + $1)) $Y $Z 3"; tell "wait 5"; echoed "marked-$1"; }
saved() {   # saved <N> <3 or 0>: enter the world and look at case N's block
  enter "check-$1"
  tell "cells $((X + $1)) $Y $Z $((X + $1)) $Y $Z"
  until_true 30 "cells line" in_log '^\[live\] cells '
  in_log "^\[live\] cells $2:" || fail "block $1 should be $2: $(log | grep '^\[live\] cells ' | tail -1)"
}
stays_up() {   # an ordinary launch: the menu is up and the same process is still there 4 s later
  until_true 60 "engine start" in_log 'context live'
  local p; p="$(pid)"; sleep 4
  [ -n "$p" ] && [ "$(pid)" = "$p" ] || fail "the app did not stay up after it was opened"
}
swipe_away() {   # what removing the card from Recents does
  local id
  id="$(adb shell am stack list < /dev/null | tr -d '\r' | awk -v p="$PKG/" '/id=[0-9]/ && /^(Root|Stack)/ {sub(/.*[ (]?id=/, ""); s = $1} index($0, p) && s != "" {print s; exit}')"
  [ -n "$id" ] || fail "no task for the app in 'am stack list'"
  adb shell am stack remove "$id" < /dev/null
}

case_ "home and back"
launch; enter 1; mark 1
p="$(pid)"
home
until_true 20 "save on leaving" in_log 'leaving the app: save status 0'
sleep 2
front
echoed back
[ "$(pid)" = "$p" ] || fail "coming back started a new process"
log | grep 'leaving the app'

case_ "ended in the background"
mark 2; home; sleep 1
end=$((SECONDS + 20))
until gone; do [ $SECONDS -lt $end ] || fail "am kill did not end it"; adb shell am kill "$PKG" < /dev/null; sleep 0.5; done
launch; saved 1 3
launch; saved 2 3

case_ "control: ended with no warning"   # nothing can save here, so this shows the checks above can fail
mark 3
launch; saved 3 0

case_ "low memory"
mark 4
adb shell am send-trim-memory "$PKG" RUNNING_CRITICAL < /dev/null
echoed after-trim
launch; saved 4 3

case_ "closed from Recents"
mark 5; home; sleep 1; swipe_away
until_true 10 "end of the process" gone
java_log 'closing: engine ended' || fail "the engine did not end by itself"
front; stays_up
launch; saved 5 3

case_ "closed while in front"
mark 6; swipe_away
until_true 10 "end of the process" gone
launch; saved 6 3

case_ "left while a world loads"
launch
tell "open lifecycle"; home; sleep 2; front
echoed loaded
swipe_away
until_true 10 "end of the process" gone
launch; saved 6 3

case_ "the activity made again"   # a system overlay changes, as a theme or a navigation setting does
mark 7
p="$(pid)"
nav=com.android.internal.systemui.navbar.gestural
if adb shell cmd overlay list < /dev/null | grep -qF "[x] $nav"; then change=disable; back=enable; else change=enable; back=disable; fi
adb shell cmd overlay "$change" --user 0 "$nav" < /dev/null
until_true 30 "new process" replaced "$p"
stays_up
java_log 'opening again' || fail "the app was opened again by something else"
adb shell cmd overlay "$back" --user 0 "$nav" < /dev/null
sleep 3
launch; saved 7 3

case_ "the GL context lost"
launch --lose-context; enter 8; mark 8
p="$(pid)"
home
until_true 20 "loss of the context" in_log 'lose-context: context destroyed'
sleep 1
front
until_true 30 "new process" replaced "$p"
sleep 1
adb exec-out screencap -p < /dev/null > "$OUT/lifecycle-context-lost.png"   # with the message
stays_up
java_log 'starting again, reason 1' || fail "the restart did not come from the lost context"
launch; saved 8 3

adb shell am force-stop "$PKG" < /dev/null
echo "lifecycle: ALL PASS"

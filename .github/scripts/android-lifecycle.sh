#!/usr/bin/env bash
# Leaving the app and coming back, for real: every way Android ends or restarts it, with a world open and one unsaved
# block per case; then the Back button and the on-screen keyboard. Needs the debug APK on the running emulator, or on a phone on adb (unlocked).
#   android-lifecycle.sh <output dir> [regex of the cases to run]
# The engine is driven through --live-cmds; a block that is there after the next launch was saved.
set -euo pipefail
OUT="$1"
ONLY="${2:-.}"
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
  adb exec-out screencap -p < /dev/null > "$OUT/lifecycle-failed-${CASE// /-}.png" || true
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
FAILED=""
case_() {   # case_ <function> <name>: every case runs, whatever became of the one before
  local rc
  CASE="$2"
  grep -qE -- "$ONLY" <<< "$CASE" || return 0
  echo "== $CASE"
  adb logcat -c < /dev/null || true
  set +e; (set -e; "$1"); rc=$?; set -e   # not `if ! (…)`: that would switch -e off inside
  [ $rc = 0 ] || FAILED="$FAILED; $CASE"
}

launch() {   # a fresh process with the live-command file; launch [more options]
  adb shell am force-stop "$PKG" < /dev/null
  app rm -f "$LOG" "$LIVE"
  adb shell "am start -W -n $ACTIVITY --es args '--live-cmds=/data/user/0/$PKG/$LIVE $*'" < /dev/null > /dev/null
  until_true 60 "engine start" in_log '^\[live\] tailing'
}
enter() { tell "open lifecycle"; tell "tp $X 70 $Z"; tell "wait 30"; echoed "in-$1"; }
in_world() { launch "${@:2}"; enter "$1"; mark "$1"; }   # in_world <N> [more options]
mark() { tell "set $((X + $1)) $Y $Z 3"; tell "wait 5"; echoed "marked-$1"; }
saved() {   # saved <N> <3 or 0>: enter the world and look at case N's block
  enter "check-$1"
  tell "cells $((X + $1)) $Y $Z $((X + $1)) $Y $Z"
  until_true 30 "cells line" in_log '^\[live\] cells '
  in_log "^\[live\] cells $2:" || fail "block $1 should be $2: $(log | grep '^\[live\] cells ' | tail -1)"
}
ordinary_log() { local l; l="$(log)"; grep -q 'context live' <<< "$l" && ! grep -q 'EDEN_ARGS=' <<< "$l"; }   # not the last run's
stays_up() {   # an ordinary launch: the menu is up and the same process is still there 4 s later
  until_true 60 "engine start" ordinary_log
  local p; p="$(pid)"; sleep 4
  [ -n "$p" ] && [ "$(pid)" = "$p" ] || fail "the app did not stay up after it was opened"
}
swipe_away() {   # what removing the card from Recents does
  local id
  id="$(adb shell am stack list < /dev/null | tr -d '\r' | awk -v p="$PKG/" '/id=[0-9]/ && /^(Root|Stack)/ {sub(/.*[ (]?id=/, ""); s = $1} index($0, p) && s != "" {print s; exit}')"
  [ -n "$id" ] || fail "no task for the app in 'am stack list'"
  adb shell am stack remove "$id" < /dev/null
}

home_and_back() {
  in_world 1
  local p; p="$(pid)"
  home
  until_true 20 "save on leaving" in_log 'leaving the app: save status 0'
  sleep 2
  front
  echoed back
  [ "$(pid)" = "$p" ] || fail "coming back started a new process"
  log | grep 'leaving the app'
}
ended_in_background() {
  in_world 2
  home; sleep 1
  local end=$((SECONDS + 20))
  until gone; do [ $SECONDS -lt $end ] || fail "am kill did not end it"; adb shell am kill "$PKG" < /dev/null; sleep 0.5; done
  launch; saved 2 3
}
control() {   # nothing can save here, so this shows the other cases can fail
  in_world 3
  launch; saved 3 0
}
low_memory() {
  in_world 4
  adb shell am send-trim-memory "$PKG" RUNNING_CRITICAL < /dev/null
  echoed after-trim
  launch; saved 4 3
}
closed_from_recents() {
  in_world 5
  home; sleep 1; swipe_away
  until_true 10 "end of the process" gone
  front; stays_up   # Android may have killed it in the middle of closing, so its own "closing" line may be missing
  launch; saved 5 3
}
closed_in_front() {
  in_world 6
  swipe_away
  until_true 10 "end of the process" gone
  front; stays_up
  launch; saved 6 3
}
left_while_loading() {
  in_world 7; tell "save"; echoed saved-by-hand
  launch
  tell "open lifecycle"; home; sleep 2; front
  echoed loaded
  swipe_away
  until_true 10 "end of the process" gone
  launch; saved 7 3
}
made_again() {   # a system overlay changes, as a theme or a navigation setting does
  local p change back nav=com.android.internal.systemui.navbar.gestural
  in_world 8
  p="$(pid)"
  if adb shell cmd overlay list < /dev/null | grep -qF "[x] $nav"; then change=disable; back=enable; else change=enable; back=disable; fi
  adb shell cmd overlay "$change" --user 0 "$nav" < /dev/null
  until_true 30 "new process" replaced "$p"
  stays_up
  java_log 'opening again' || fail "the app was opened again by something else"
  adb shell cmd overlay "$back" --user 0 "$nav" < /dev/null
  sleep 3
  launch; saved 8 3
}
context_lost() {
  in_world 9 --lose-context
  local p; p="$(pid)"
  home
  until_true 20 "loss of the context" in_log 'lose-context: context destroyed'
  sleep 1
  front
  until_true 30 "new process" replaced "$p"
  sleep 2   # API 36 shows the window 1.8 s after the process starts; the message is up for 3.5 s
  adb exec-out screencap -p < /dev/null > "$OUT/lifecycle-context-lost.png"   # with the message
  stays_up
  java_log 'starting again, reason 1' || fail "the restart did not come from the lost context"
  launch; saved 9 3
}
press() { adb shell input keyevent "$1" < /dev/null; }
back_leaves() {
  launch
  local p; p="$(pid)"
  press KEYCODE_BACK
  until_true 20 "Back on the home screen" in_log 'Back on the home screen: leaving the app'
  until_true 20 "save on leaving" in_log 'leaving the app: save status 1'   # 1: no world open
  front
  echoed back
  [ "$(pid)" = "$p" ] || fail "coming back started a new process"
}
keyboard_up() { log | grep '^\[eden-input\] keyboard' | tail -1 | grep -q 'keyboard [1-9]'; }
keyboard() {   # the field is lifted clear of the keyboard; Back puts the keyboard away, then closes the dialog
  local was line cover high bottom lift
  was="$(adb shell settings get secure show_ime_with_hard_keyboard < /dev/null | tr -d '\r')"
  if [ "$was" = null ]; then was="delete secure show_ime_with_hard_keyboard"; else was="put secure show_ime_with_hard_keyboard $was"; fi
  trap "adb shell settings $was < /dev/null > /dev/null" EXIT   # each case is a subshell
  adb shell settings put secure show_ime_with_hard_keyboard 1 < /dev/null   # an emulator counts as having one
  launch
  tell "prompt first"
  until_true 30 "keyboard" in_log '^\[eden-input\] keyboard [1-9]'
  sleep 2
  adb exec-out screencap -p < /dev/null > "$OUT/keyboard.png"
  line="$(log | grep '^\[eden-input\] keyboard [1-9]' | tail -1)"; echo "$line"
  read -r cover high bottom lift < <(sed -E 's/.*keyboard ([0-9]+) of ([0-9]+) px, field -?[0-9]+\.\.([0-9]+), lift ([0-9]+)/\1 \2 \3 \4/' <<< "$line")
  [ $((bottom - lift)) -le $((high - cover)) ] || fail "the keyboard covers the field: $line"
  adb shell input text abc < /dev/null
  press KEYCODE_ENTER
  until_true 20 "the typed text" in_log '^\[live\] prompt 0 first[Aa]bc$'   # a phone's keyboard may capitalise
  until_true 20 "end of the lift" in_log '^\[eden-input\] keyboard 0 of .* lift 0$'
  tell "prompt second"   # at once: Android may still be hiding the first one's keyboard
  sleep 4
  until_true 20 "keyboard for the second dialog" keyboard_up
  press KEYCODE_BACK
  sleep 2
  ! in_log '^\[live\] prompt 1 ' || fail "the first Back closed the dialog, not only the keyboard"
  press KEYCODE_BACK
  until_true 20 "Cancel from the second Back" in_log '^\[live\] prompt 1 '
}

case_ home_and_back "home and back"
case_ ended_in_background "ended in the background"
case_ control "control: ended with no warning"
case_ low_memory "low memory"
case_ closed_from_recents "closed from Recents"
case_ closed_in_front "closed while in front"
case_ left_while_loading "left while a world loads"
case_ made_again "the activity made again"
case_ context_lost "the GL context lost"
case_ back_leaves "Back on the home screen"
case_ keyboard "the on-screen keyboard"

adb shell am force-stop "$PKG" < /dev/null
[ -z "$FAILED" ] || { echo "::error::lifecycle, red:${FAILED#;}"; exit 1; }
echo "lifecycle: ALL PASS"

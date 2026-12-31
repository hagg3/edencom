#!/usr/bin/env bash
# One run of the installed debug APK on the running emulator (or a phone on adb), as if it were the binary:
#   android-run.sh <engine options>
# prints the run's log and exits with the engine's code. The options travel as the intent extra `args`, so none may
# hold a space. The log is read out of the app's private storage with run-as, which only a debug build allows, and its
# last line "[eden] exit rc=N" is the exit code: `am start` returns none. ANDROID_LIMIT is the time limit in seconds.
# Exit 3: the app died or ran out of time (never above 128, which run-gate.sh takes for a signal and runs gdb).
set -uo pipefail
PKG=io.github.hagg3.emod.debug
ACTIVITY="$PKG/io.github.hagg3.emod.EmodActivity"
LOG=files/Documents/emod-last-run.log
END=$((SECONDS + ${ANDROID_LIMIT:-600}))
TMP="$(mktemp)"
trap 'rm -f "$TMP"' EXIT

adb shell am force-stop "$PKG" < /dev/null
adb shell run-as "$PKG" rm -f "$LOG" < /dev/null
adb shell "am start -W -n $ACTIVITY --es args '$*'" < /dev/null > /dev/null
FIRST="$(adb shell pidof "$PKG" < /dev/null)"   # another process later is the app started again, without the options

die() {
  cat "$TMP"
  echo "android-run FAIL: $1"
  adb logcat -d -b crash < /dev/null | tail -60
  exit 3
}

gone=0
while [ $SECONDS -lt $END ]; do
  adb exec-out run-as "$PKG" cat "$LOG" < /dev/null 2> /dev/null | tr -d '\r' > "$TMP"
  rc="$(sed -n 's/^\[eden\] exit rc=//p' "$TMP")"
  if [ -n "$rc" ]; then
    cat "$TMP"
    case "$rc" in [0-9]|[1-9][0-9]) exit "$rc" ;; *) exit 3 ;; esac
  fi
  now="$(adb shell pidof "$PKG" < /dev/null)"
  if [ -n "$now" ] && [ "$now" = "${FIRST:=$now}" ]; then gone=0; else gone=$((gone + 1)); fi
  [ $gone -lt 3 ] || die "the app died before it logged its exit code"
  sleep 2
done
die "no exit code in the log after ${ANDROID_LIMIT:-600} s"

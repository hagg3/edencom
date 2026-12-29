#!/usr/bin/env bash
# android-headless.sh <stage dir>: runs the headless geometry gate on a booted emulator, from a shell, with no APK.
# <stage dir> is android.yml's artifact: eden_headless, libmain.so, libSDL3.so and bundle/.
set -euo pipefail
STAGE="$1"; D=/data/local/tmp/emod; HERE="$(cd "$(dirname "$0")" && pwd)"
adb shell "rm -rf $D && mkdir -p $D"
adb push "$STAGE/." "$D/" > /dev/null
adb shell "chmod 755 $D/eden_headless"
run() {   # <log> <args...>; stdout goes to the log file the game writes, so fetch that
  local log="$1" rc=0; shift
  adb shell "cd $D && rm -rf docs && LD_LIBRARY_PATH=$D EDEN_LOG=$D/$log SDL_AUDIO_DRIVER=dummy ./eden_headless --headless --bundle=$D/bundle --docs=$D/docs $*" || rc=$?
  adb pull "$D/$log" "$log" > /dev/null || true
  if [[ $rc -ne 0 ]]; then
    echo "$log: exit $rc"; tail -40 "$log" || true
    adb logcat -d -b crash | tail -60
    return "$rc"
  fi
}
run android-64z.log --stage1 --shadows=off
run android-256z.log --stage1 --shadows=off --height=256
python3 "$HERE/check-stage1.py" android-64z.log android-256z.log

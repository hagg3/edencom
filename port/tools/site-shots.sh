#!/bin/sh
# Make the website's screenshots. Usage: port/tools/site-shots.sh [--convert-only]   (macOS: needs sips; build native first)
# World pictures: port/tools/site-shots/worlds.json (camera, time of day, keys pressed) in worlds from Get Worlds'
# Featured list, downloaded here, shot by port/tools/world-shots.py and deleted again. Menu pictures: the --shot tour.
# Everything temporary lives in TESTERS/site-shots/ and goes at the end (--convert-only: reuse the frames there, keep them).
# To add a picture: a shot in worlds.json + a line below + the page in site/src/.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
BIN="$ROOT/native/build/eden_native"
OUT="$ROOT/site/static/img"
RAW="$ROOT/TESTERS/site-shots"
LIST="$ROOT/port/tools/site-shots/worlds.json"
QUIET="--set=music=0 --set=music_volume=0 --set=ambience_volume=0"
export SDL_AUDIO_DRIVER=dummy
command -v sips >/dev/null || { echo "sips not found (macOS only)" >&2; exit 1; }
if [ "$1" != --convert-only ]; then
  [ -x "$BIN" ] || { echo "build native first: $BIN missing" >&2; exit 1; }
  trap 'rm -rf "$RAW"' EXIT
  mkdir -p "$RAW/worlds" "$RAW/out" "$RAW/menu" "$RAW/home" "$RAW/docs1" "$RAW/docs2"
  for id in $(python3 -c 'import json,sys; print(*sorted({w["id"] for w in json.load(open(sys.argv[1])) if not w.get("new")}))' "$LIST"); do
    mkdir -p "$RAW/worlds/$id"
    curl -sf -m 120 -o "$RAW/worlds/$id/$id.gz" "http://files2.edengame.net/$id.eden" || echo "no download: $id" >&2
  done
  (cd "$RAW/menu" && "$BIN" --shot=s --docs="$RAW/docs1" $QUIET >/dev/null 2>&1) &
  (cd "$RAW/home" && "$BIN" --shot=s --window=1366x1024 --docs="$RAW/docs2" $QUIET >/dev/null 2>&1) &
  python3 "$ROOT/port/tools/world-shots.py" "$LIST" --worlds="$RAW/worlds" --out="$RAW/out" --jobs=2
  wait
fi

# conv SRC.bmp NAME W H: JPEG q80
conv() { sips -s format jpeg -s formatOptions 80 -z "$4" "$3" "$1" --out "$OUT/$2.jpg" >/dev/null; }
world() { conv "$RAW/out/$1.bmp" "$2" 1280 720; }
world 1607531887-marabella-dusk marabella-dusk      # the home hero and the link-preview card
world 1579312122-cathedral      cathedral
world 1592031274-tokyo-day      tokyo
world 1376537202-hogwarts       hogwarts
world 1398160310-villas         villas
world 1603219072-palaisia       palaisia
world 1523102817-olympus        olympus
world 1436066868-retro          retro
world 1331939814-mario          mario-castle
world cottage-small-blocks      small-blocks
world cottage-small-close       small-blocks-close
world 1398160310-select         build-select
world 1398160310-paste          build-paste
world 1398160310-map            ui-map
world 1398160310-hud            ui-hud
world 1398160310-picker         ui-picker-blocks
world 1398160310-colors         ui-picker-colors
for n in newworld browser-current settings-video settings-controls-controller-buttons console-help mod-menu; do
  conv "$RAW/menu/s-$n.bmp" "ui-$n" 1136 640
done
sips -c 768 1366 --cropOffset 200 0 "$RAW/home/s-home.bmp" --out "$RAW/home/crop.bmp" >/dev/null
conv "$RAW/home/crop.bmp" ui-home 1280 720
du -ch "$OUT"/*.jpg | tail -1

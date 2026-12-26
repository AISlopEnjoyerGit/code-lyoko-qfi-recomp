#!/usr/bin/env bash
# packaging/ci/play.sh DATA PICTURE - starts the game made in DATA and takes a picture of the screen while it draws
set -uo pipefail
DATA=$1 PICTURE=$2 PROGRAM=${3:-} GAME=${4:-}
picture() { if [ "$(uname)" = Darwin ]; then screencapture -x "$1"; else import -window root "$1"; fi; }
if [ -n "$PROGRAM" ]; then # the setup's window: choosing, and making with the textures switched off
  LYOKO_SETUP_KEYS=0,0,0,38,38,0,13,0,40,0,13 "$PROGRAM" "--game=$GAME" "--data=$DATA-window" > "$DATA/window.log" 2>&1 &
  PID=$!
  sleep 5; picture "${PICTURE%.png}-choose.png"; sleep 4; picture "${PICTURE%.png}-make.png"; sleep 45; picture "${PICTURE%.png}-ready.png"
  kill $PID; wait $PID; cut -c1-300 "$DATA/window.log" | tail -5
  # the program that enlarges the textures, on one picture
  mkdir -p "$DATA/up"; cp "$(dirname "$0")/../linux/codelyoko.png" "$DATA/up/in.png"
  (cd "$DATA/Game/upscale" && ./realesrgan-ncnn-vulkan -i "$DATA/up/in.png" -o "$DATA/up/out.png" -n realesr-animevideov3 -s 4 -f png 2>&1 | tail -4)
  ls -la "$DATA/up"
fi
export LYOKO_DATA=$DATA LYOKO_NO_DIALOGS=1 LYOKO_ALLOW_CPU_ADAPTER=1
LOG=$DATA/play.log
"$DATA/Game/CodeLyokoQFI" > "$LOG" 2>&1 &
PID=$!
for i in $(seq 1 400); do
  sleep 1
  kill -0 $PID 2>/dev/null || break
  [ "$i" = 8 ] && picture "$PICTURE"
done
if kill -0 $PID 2>/dev/null; then echo 'still running after seven minutes'; kill -9 $PID; CODE=124; else wait $PID; CODE=$?; fi
grep -v '^\[gx\]\|^\[os\]' "$LOG" | tail -n "${LINES_SHOWN:-40}" | cut -c1-220
echo "the game ended with $CODE"
grep '=> 0x' "$LOG"
[ $CODE = 0 ] && grep -q '=> 0x46 ' "$LOG" && echo 'RIGHT: the arithmetic of the guest is 70'

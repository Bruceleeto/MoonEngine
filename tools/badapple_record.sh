#!/usr/bin/env bash
# Record the BAD APPLE car wall into a video, with the song laid on top.
#
# The wall advances on its own clock, so this is a plain screen capture of the
# player plus a mux of the audio. Run it on the machine that actually renders in
# real time (Baki); a software-GL box will record a slideshow.
#
#   badapple_record.sh --pack mods/badapple.bpack --audio bad-apple.mp3 \
#                      --out badapple-wall.mp4 [--duration 219] [--display :99]
#
# Options
#   --game <cmd>     command that starts the wall (default: Linux MoonEngine with the pack)
#   --display <d>    X display to grab on Linux (default :99); on Windows gdigrab is used
#   --fps <n>        capture rate (default 30, keep it equal to the pack's fps)
#   --duration <s>   seconds to capture (default: the pack's length + 2)
#   --size <WxH>     capture size (default 1600x900)
set -euo pipefail

PACK=""; AUDIO=""; OUT=""; FPS=30; DUR=""; DISP=":99"; SIZE="1600x900"; GAME=""
while [ $# -gt 0 ]; do
    case "$1" in
        --pack) PACK="$2"; shift 2 ;;
        --audio) AUDIO="$2"; shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        --fps) FPS="$2"; shift 2 ;;
        --duration) DUR="$2"; shift 2 ;;
        --display) DISP="$2"; shift 2 ;;
        --size) SIZE="$2"; shift 2 ;;
        --game) GAME="$2"; shift 2 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
done
[ -n "$PACK" ] && [ -n "$OUT" ] || { echo "need --pack and --out" >&2; exit 2; }

# pack length = frames / fps, straight from the 16-byte header
read -r COLS ROWS PFPS FRAMES < <(python3 - "$PACK" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read(16)
m, ver, c, r, fps, n = struct.unpack('<4sHHHHI', d)
if m != b'BAPP' or ver != 1:
    sys.exit("not a .bpack v1")
print(c, r, fps, n)
PY
)
[ -n "$DUR" ] || DUR=$(python3 -c "print(round($FRAMES/$PFPS + 2, 2))")
echo "pack ${COLS}x${ROWS} ${FRAMES} frames @ ${PFPS} fps -> capturing ${DUR}s at ${FPS} fps"

RAW="${OUT%.*}.capture.mkv"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        GRAB=(-f gdigrab -framerate "$FPS" -i desktop)
        ;;
    *)
        GRAB=(-f x11grab -framerate "$FPS" -video_size "$SIZE" -i "$DISP")
        ;;
esac

if [ -z "$GAME" ]; then
    echo "no --game given: start the wall yourself inside ${DUR}s"
    sleep 5
fi

ffmpeg -y -v warning "${GRAB[@]}" -t "$DUR" -c:v libx264 -preset veryfast -crf 18 "$RAW" &
REC=$!
if [ -n "$GAME" ]; then
    bash -c "$GAME" >/dev/null 2>&1 &
    GAMEPID=$!
    sleep "$DUR"
    kill "$GAMEPID" 2>/dev/null || true
fi
wait "$REC" 2>/dev/null || true

if [ -n "$AUDIO" ]; then
    ffmpeg -y -v warning -i "$RAW" -i "$AUDIO" -c:v copy -c:a aac -b:a 192k -shortest "$OUT"
    rm -f "$RAW"
else
    mv "$RAW" "$OUT"
fi
ffprobe -v error -show_entries format=duration,size -of default=nw=1 "$OUT"
echo "wrote $OUT"

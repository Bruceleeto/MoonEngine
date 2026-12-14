#!/bin/bash
# Sound Lab — DRIVE mode (docs/SOUND-LAB.md, slice S4).
# Runs the real race physics with the AI driving the hero car (the same conductor,
# gearbox.c auto_gear, torque curve and shift timing as GT4), no window, and captures
# the game's own audio straight from the mixer to a WAV.
#
# usage: sound_lab_drive.sh <car> <course> <seconds> <out.wav> [extra MoonEngine args]
set -u
CAR="${1:-r34_skyline_gtr_m_nur_02}"
COURSE="${2:-tsukuba}"
SECS="${3:-12}"
OUT="${4:-/tmp/sound_lab_drive.wav}"
shift 4 2>/dev/null || true
ISO="${MOON_ISO:-/mnt/ssd/gt4/Gran Turismo 4 (USA) (v2.00).iso}"
BIN="${MOON_BIN:-/home/or/moonengine/build-linux/MoonEngine}"
WORK=$(mktemp -d /tmp/moon-soundlab-XXXXXX)
cd "$WORK" || exit 1
# the audio device writes sdlaudio.raw at 48 kHz stereo s16
export SDL_AUDIODRIVER=disk XDG_DATA_HOME="$WORK/x" MOON_CAPTURE_NO_MUSIC=1
RUN=()
if [ -z "${DISPLAY:-}" ]; then RUN=(xvfb-run -a -s "-screen 0 640x480x24"); fi
timeout $((SECS + 40)) "${RUN[@]}" "$BIN" "$ISO" --drive --ai-lab --ai-lab-all vanilla \
  --race-course "$COURSE" --race-car "$CAR" --field-size 2 --window 640x480 > game.log 2>&1 &
GP=$!
# wait until the mixer has been running for a moment, then record SECS of it
for i in $(seq 1 80); do grep -aq "race audio: car 0" game.log && break; sleep 0.25; done
S0=$(stat -c%s sdlaudio.raw 2>/dev/null || echo 0)
sleep "$SECS"
S1=$(stat -c%s sdlaudio.raw 2>/dev/null || echo 0)
kill $GP 2>/dev/null
wait $GP 2>/dev/null
echo "sound lab drive: car=$CAR course=$COURSE records=$(( (S1 - S0) / 192000 ))s"
[ "$S1" -gt "$S0" ] || { echo "sound lab drive: no audio captured"; exit 1; }
python3 - "$WORK/sdlaudio.raw" "$S0" "$S1" "$OUT" <<'PY'
import sys, wave
raw, s0, s1, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
with open(raw, 'rb') as f:
    f.seek(s0); data = f.read(s1 - s0)
w = wave.open(out, 'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(48000)
w.writeframes(data); w.close()
print(f"sound lab drive: wrote {out} ({len(data)//4} frames)")
PY
echo "$WORK"

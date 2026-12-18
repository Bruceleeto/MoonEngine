#!/bin/bash
# Saves the same physics frames from the PC build and the Dreamcast race ELF
# (in Flycast) and compares them: pc/shots/cmp_<frame>.png is PC, Dreamcast
# and difference side by side. The AI drives every car in both builds.
#   COURSE=route5 tools/compare_frames.sh [frame...]        (default 900 1200; FLYCAST=./testcast)
# Before about 800 the PC is on the rolling start's TV camera.
cd "$(dirname "$0")/.." || exit 1
[ $# -gt 0 ] || set -- 900 1200
frames=$(printf '%s\n' "$@" | sort -n)
shots=pc/shots
course=${COURSE:-$(cat pc/dc/course.txt 2>/dev/null || echo tsukuba)}
logs=build-logs
mkdir -p "$shots" "$logs"
was=$(cat pc/dc/course.txt 2>/dev/null)
echo "$course" > pc/dc/course.txt
trap 'rm -f "$shots/frames.txt"; if [ -n "$was" ]; then echo "$was" > pc/dc/course.txt; else rm -f pc/dc/course.txt; fi' EXIT # its presence puts the ELF in this mode
echo $frames > "$shots/frames.txt"
# the PC with GT4's own look (preset Classic), in a settings folder of its
# own; PRESET=Enhanced for the other
user=$PWD/$shots/user/MoonEngine/MoonEngine
mkdir -p "$user"
printf 'preset=%s\nmodified=0\ngraphics.fullscreen=0\n' "${PRESET:-Classic}" > "$user/options.ini"
export XDG_DATA_HOME=$PWD/$shots/user
for f in $frames; do
    n=$(printf %04d "$f")
    rm -f "$shots/pc_$n.png" "$shots/dc_$n.ppm" "$shots/cmp_$n.png"
    MOON_RACE_BSPEC=1 MOON_RACE_VIEW=1 MOON_RACE_SPEED=6 MOON_RACE_FREEZE_AT=$f \
        MOON_RACE_SIM_FRAME_AT=$f MOON_RACE_SIM_FRAME_SHOT="$shots/pc_$n.png" \
        timeout 45 build/linux/MoonEngine --drive --race-course "$course" pc \
        > "$logs/cmp_pc_$n.log" 2>&1 &
done
# framebuffer emulation: without it Flycast keeps the picture out of VRAM
env -u XDG_DATA_HOME "${FLYCAST:-./testcast}" -config config:rend.EmulateFramebuffer=yes MoonEngine_race.elf \
    > "$logs/cmp_dc.log" 2>&1 &
dc=$!
last=$shots/dc_$(printf %04d "$(echo "$frames" | tail -1)").ppm
for _ in $(seq 90); do # the ELF's last line is printed once the file is closed
    grep -q "shot: /${last}" "$logs/cmp_dc.log" && break
    kill -0 $dc 2>/dev/null || break
    sleep .5
done
kill $dc 2>/dev/null
wait
grep -h "^state" "$logs"/cmp_dc.log $(for f in $frames; do printf "$logs/cmp_pc_%04d.log " "$f"; done)
python3 -I tools/compare_frames.py "$shots" $frames

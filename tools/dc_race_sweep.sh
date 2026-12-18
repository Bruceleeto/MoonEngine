#!/bin/bash
# Races courses from the menus in the Dreamcast simulator (make dc, make dcsim):
#   tools/dc_race_sweep.sh [course...]     all race courses without any named
# The menus first: they leave the heap in pieces, a race started directly does not.
# MEGS=32 RAM, JOBS=5 at once. Prints a line a course; BAD ones need a look.
cd "$(dirname "$0")/.." || exit 1
export MEGS=${MEGS:-32}
one() {
    local d; d=$(mktemp -d) || exit 1
    mkdir -p "$d/shots"; cp -r pc/user "$d/user"
    cat > "$d/shots/menu.txt" <<'END'
3000 until TopRoot
1500 until GameRoot
1500 until CategoryRoot
1500 until CourseRoot
2900 until MakerRoot
2000 until CarRoot
2500 until SettingPopup
1500 key 1073741905
2000 key 1073741905
2500 key 1073741905
3000 key 1073741905
3700 key 13
0 wait ArcadeRoot
3000 until race
4500 quit
END
    DCSIM_COURSE=$1 DCSIM_DIR=$d DCSIM_MEGS=$MEGS timeout -s KILL 50 build/dcsim/MoonEngine /pc > "$d/log" 2>&1
    local code=$? ok=BAD oom; oom=$(grep -ac 'Out of memory' "$d/log")
    [ $code = 0 ] && [ "$oom" = 0 ] && grep -aq "race view: $1 and 6 cars loaded" "$d/log" && ok=ok
    echo "$ok $1 exit=$code oom=$oom 2d_left_out=$(grep -ac 'no VRAM for' "$d/log")"
    rm -rf "$d"
}
export -f one
if [ $# = 0 ]; then set -- $(cd pc/dc/crs && ls *.dcm | sed 's/\.dcm$//' | grep -v '^ss_'); fi
printf '%s\n' "$@" | xargs -P "${JOBS:-5}" -I{} bash -c 'r=$(one {}); case $r in BAD*) r=$(one {});; esac; echo "$r"'

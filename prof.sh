#!/bin/sh
# prof.sh - what drawing costs on the Pico's Cortex-M33, in instructions per frame (QEMU counts them exactly), and
# a check that a speed change leaves the picture the same. Method and numbers: PICO.md, "What drawing costs".
#
# usage: ./prof.sh [NAME...]             run the scenes (default: all five), in parallel, one line each:
#                                        "NAME draw min/median/p95/max M insns, N frames", then the worst p95
#        ./prof.sh --update [--spike N] ...  the same for the UPDATE (game_update to game_plan): build/prof/upd-NAME.frames is its
#                                        instructions per frame, build/log/prof-upd-NAME.log the split (--spike N: only frames of N insns+)
#        ./prof.sh --quick ...            for iterating: walk only (--same: walk and turn), 130 frames; NOT the full run's numbers
#        Results are kept in ~/.cache/lk-prof by what ran (image, emulator, keys), for every lane: an unchanged image is not
#        run again. NOCACHE=1 runs everything; LK_PROF_CACHE=dir moves it.
#        ./prof.sh --flags "-DLK_GOV=1" ...  the same with extra compile flags (own elfs; not for --same)
#        ./prof.sh --elf PATH            profile this -g elf instead of building one (night is skipped unless --elf-night PATH)
#        ./prof.sh --stats [NAME...]     how the frame is drawn, one line a scene (an LK_STATS build, render.c): shares of the pixels by path
#                                        (flat 4x4 fill, 2x2 flat, 2x2 traced), why the cells split, rays a frame, colouring insns a pixel
#                                        (from the last prof log of that scene). Raw counts: build/prof/NAME.stats
#        ./prof.sh --pics DIR [NAME...]  the picture of each scene at frames 70 130 200 260 as DIR/NAME-FRAME.ppm (for ./picdiff.sh
#                                        against another tree's DIR: how far a change that alters the picture moves it)
#        ./prof.sh --same BASE [NAME...] every frame of every scene, built at git rev BASE and built from this tree, must
#                                        show the same picture (a CRC of the screen per frame); exit 1 and the first
#                                        frame that differs, per scene, if not
#        $SELF/prof.sh --flame [NAME...]     the heat camera: cycles, not instructions (a model of the flash cache, PICO.md "The heat camera"), with call
#                                        stacks: build/prof/NAME.folded (folded stacks, weight = cycles; opens in speedscope.app), build/log/flame-NAME.log,
#                                        one line a scene; exit 1 if a check fails. Runs the image with the hot code in SRAM as the board has it;
#                                        --flash: everything in flash; --miss N / --taken N: the model's penalties; --det: run twice, the folded files must match;
#                                        --unacc-max PCT: limit for the unattributed share (5)
#                                        --xip simple: the old model (flat miss 50, LRU); default qmi (miss 110, 50 when the line follows the last fill, random way)
#        ./prof.sh --calib               still and walk, hot-in-SRAM and all-in-flash, against the gem5 numbers (build/log/flame-calib.log)
#        ./prof.sh --hot SCENE           the 10 hottest leaves of that scene (runs --flame): "self_pct path;a;b;c" lines, then "total CYCLES_PER_FRAME"
#        ./prof.sh --measure             --flame on still walk turn tree night; last line JSON {"total": N, "scenes": {...}}, median cycles a frame
# Scenes (one world, seed 1, 260 frames; the first SKIP frames are not measured): still = walk 160 frames to open
# grass and stand; walk = walk forward all the time; turn = turn all the time; tree = turn left 15 frames, face a
# tree; night = still, with the clock set to late evening (LK_START_TOD).
# HOTEL=1 ./prof.sh ...: the HOTEL flavour (games/hotel/MEASURE.md). Scenes: hlobby (the hub, turning), hhall (a long hall, floor 1, walking), hroom3 (a creature room
# with 3 lights, turning), hlamps7 (the hall with the lamp and 6 lit lamps, walking), hhall8 (the same hall on floor 8), hroof (the roof, turning). One elf a scene
# (build/prof/h-NAME[-sram].elf); --same BASE works (BASE must have games/hotel/scene.c); --stats, --pics are not for hotel scenes.
# Output: build/prof/NAME.ppm (last frame), build/log/prof-NAME.log (the split per function, by symbol and
# inline-aware, and the top source lines). Drawing = game_plan() to game_audio() in hal/hal_picoplay.c (hal/qemu/prof_plugin.c).
# The runner is the console's; the game is the folder it runs for: GAME=dir (default: the current folder), whose Makefile includes
# console.mk. PROF_SRC = the source folders of the game (what makes an image stale), default "src". A game's wrapper sets both.
SELF=$(cd "$(dirname "$0")" && pwd)
GAME=${GAME:-$(pwd)}; PROF_SRC=${PROF_SRC:-src}; export GAME PROF_SRC
cd "$GAME" || exit 1
ROOT=$(pwd); P=build/prof; L=build/log
mkdir -p $P $L

SCENES='still walk turn tree night'
[ -f scenes.inc ] && . ./scenes.inc
HX=; [ "$HOTEL" = 1 ] && { HX=hotel-; SCENES="$HSCENES"; }   # (the HOTEL flavour: its own scenes, images and outputs)
ELFSFX=${ELFSFX:-}
elf_of() {   # the image of a scene: hotel scenes have one each, the others a day and a night one
  if [ -n "$HX" ]; then echo "$ROOT/$P/h-$1$ELFSFX$TAG.elf"; else case $1 in night) echo "$ELF_NIGHT";; *) echo "$ELF";; esac; fi; }
frames=260
scene_keys() { [ -n "$PROF_KEYS" ] && { echo "$PROF_KEYS"; return; }; case $1 in still|night) echo "0-159:LY=127";; walk|hhall|hlamps7|hhall8|hteam4) echo "0-999:LY=127";; turn|hlobby|hroom3|hroof) echo "0-999:RX=100";; tree) echo "0-14:RX=-127";; esac; }
scene_skip() { [ -n "$PROF_SKIP" ] && { echo "$PROF_SKIP"; return; }; case $1 in still|night) echo 170;; *) echo 60;; esac; }
NIGHT_DEF="-DLK_START_TOD='(LK_DAY_LEN*17/20)'"

flame=; flash=; hotscene=; measure=; calib=; umax=${PROF_UMAX:-5}; det=${PROF_DET:-}; MISS=${PROF_MISS:-}; TAKEN=${PROF_TAKEN:-}
quick=${PROF_QUICK:-}; stats=; pics=; same=; job=; side=; elf=; elf_night=; want=
while [ $# -gt 0 ]; do
  case $1 in
    --same) same=$2; shift;;
    --quick) quick=1; PROF_QUICK=1; export PROF_QUICK;;
    --stats) stats=1;;
    --pics) pics=$2; shift;;
    --pics-run) job=picsrun; want=$2; side=$3; shift 2;;
    --stats-run) job=statsrun; want=$2; shift;;
    --flags) PROF_FLAGS=$2; export PROF_FLAGS; shift;;
    --elf) elf=$2; shift;;
    --elf-night) elf_night=$2; shift;;
    --update) PROF_UPD=1; export PROF_UPD;;
    --spike) PROF_SPIKE=$2; export PROF_SPIKE; shift;;
    --flame) flame=1;;
    --flash) flash=1;;
    --det) det=1;;
    --miss) MISS=$2; shift;;
    --taken) TAKEN=$2; shift;;
    --xip) PROF_XIP=$2; export PROF_XIP; shift;;      # qmi (default): RP2350 flash model; simple: the old flat-miss LRU model
    --unacc-max) umax=$2; shift;;
    --hot) flame=1; hotscene=$2; want=$2; shift;;
    --measure) flame=1; measure=1;;
    --calib) flame=1; calib=1;;
    --flame-run) job=flamerun; want=$2; shift;;            # (inside: one scene under the heat camera)
    --scene) job=scene; want=$2; shift;;                 # (inside: one scene under the plugin)
    --same-run) job=samerun; want=$2; side=$3; shift 2;;  # (inside: one scene, one side, to a hash file)
    -h|--help) sed -n 2,33p "$0"; exit 0;;
    -*) echo "prof.sh: unknown option $1" >&2; exit 2;;
    *) case " $SCENES " in *" $1 "*) want="$want $1";; *) echo "prof.sh: no scene $1 (scenes: $SCENES)" >&2; exit 2;; esac;;
  esac
  shift
done
[ -n "$want" ] || { want=$SCENES; [ -n "$quick" ] && [ -z "$HX" ] && { want=walk; [ -n "$same" ] && want='walk turn'; }; }
[ -n "$measure" ] && want=$SCENES
[ -n "$calib" ] && want="still walk"
[ -n "$measure$calib" ] && { quick=; unset PROF_QUICK; }   # (kept numbers are always the full run's)
# (the board's build has the frame governor on, so the scenes are measured governed; --same compares pictures with it off)
MAKEVARS=; [ -n "$same" ] && MAKEVARS=GOV=
TAG=; [ -n "$PROF_FLAGS" ] && TAG=-f$(echo "$PROF_FLAGS" | cksum | cut -d' ' -f1)   # (extra compile flags, e.g. -DLK_GOV=1: their own elfs)

# The compile line is the Makefile's own rule for picoplay-auto.elf (so the flags cannot drift), with -g, a new
# output name and, for night, the clock. $1 = a tree (this one or a worktree of BASE), $2 = output elf, $3 = extra flags.
build_elf() {
  ( cd "$1" || exit 1
    map=-fdebug-prefix-map=$(pwd -P)=.
    if grep -qs '^armvar:' Makefile "$SELF/console.mk"; then   # flags reach every compile, in their own object dir (ccache makes a repeat free)
      make $MAKEVARS armvar OUT="$2" ARMX="-g $map $3 $PROF_FLAGS"; exit $?
    fi
    cmd=$(make $MAKEVARS -n -B build/${HX}picoplay-auto.elf 2>/dev/null | grep -e "-o build/${HX}picoplay-auto.elf" | head -1)
    [ -n "$cmd" ] || { echo "prof.sh: could not read the picoplay-auto.elf rule from $1/Makefile" >&2; exit 1; }
    cmd=$(echo "$cmd" | sed "s| -o build/${HX}picoplay-auto.elf| -g $map $3 $PROF_FLAGS -o $2|")
    eval "$cmd" ) > "$2.log" 2>&1 || { echo "prof.sh: build of $2 failed (see $2.log)" >&2; return 1; }
}
cc_of() { ( cd "${1:-.}" && make $MAKEVARS -n -B build/${HX}picoplay-auto.elf 2>/dev/null | grep -e "-o build/${HX}picoplay-auto.elf" | head -1 | awk '{print $1}' ); }
# stale OUT: 1 when OUT is missing or any source is newer
stale() { [ ! -f "$1" ] || [ -n "$(find "$SELF/core" "$SELF/hal" "$SELF/include" $PROF_SRC Makefile "$SELF/console.mk" -newer "$1" \( -name '*.c' -o -name '*.h' -o -name '*.ld' -o -name Makefile \) 2>/dev/null | head -1)" ]; }
# hotel_build FLAGS: one image a wanted scene (in parallel), the scene's own flags after FLAGS
hotel_build() {
  for n in $want; do ( e=$(elf_of $n); stale $e && eval "build_elf . $e \"$1 $(hscene_flags $n)\"" ) & done; wait
  for n in $want; do [ -f $(elf_of $n) ] || { echo "prof.sh: no image for $n" >&2; exit 1; }; done
}
# quick: fewer frames (still and night measure from frame 170, so they keep 200)
[ -n "$quick" ] && case $job-$want in scene-still|scene-night|flamerun-still|flamerun-night) frames=200;; *) frames=130;; esac
# --- the result cache: a scene's output files, under a hash of everything that decides them ---
CACHE=${LK_PROF_CACHE:-$HOME/.cache/lk-prof}
ckey() { { for f in "$@"; do if [ -f "$f" ]; then shasum < "$f"; else echo "$f"; fi; done; } | shasum | cut -c1-40; }
cget() {   # KEY FILE...: copy the kept files back; fails when there are none
  [ -z "$NOCACHE" ] && [ -d "$CACHE/$1" ] || return 1
  k=$1; shift
  for f; do cp "$CACHE/$k/$(basename "$f")" "$f" 2>/dev/null || return 1; done
  touch "$CACHE/$k"
}
cput() {   # KEY FILE...: keep the files (atomic: a half written entry is never seen)
  k=$1; shift; mkdir -p "$CACHE" && t=$(mktemp -d "$CACHE/tmp.XXXXXX") || return 0
  cp "$@" "$t"/ 2>/dev/null && [ ! -d "$CACHE/$k" ] && mv "$t" "$CACHE/$k" 2>/dev/null || rm -rf "$t"
}
addr_of() { "$NM" "$1" | awk -v s="$2" '$3==s && ($2=="t"||$2=="T"){print $1; exit}'; }

if [ "$job" = scene ]; then          # one scene under the plugin (started by the run below, one per core)
  n=$want; CC=$(cc_of); NM=${CC%gcc}nm; A2L=${CC%gcc}addr2line; PLUG=$ROOT/$P/prof_plugin.so
  e=$(elf_of $n)
  [ -n "$e" ] || { echo "$n skipped (no night elf: --elf-night PATH)" > $P/$n.line; exit 0; }
  keys=$(scene_keys $n); skip=$(scene_skip $n)
  gp=$(addr_of $e game_plan); ga=$(addr_of $e game_audio); pre=$P/$n; lg=$L/prof-$n.log
  if [ -n "$PROF_UPD" ]; then          # --update: the UPDATE's instructions (game_update to game_plan); PROF_SPIKE=N: the split of the frames over N only
    gp=$(addr_of $e game_update); ga=$(addr_of $e game_plan); pre=$P/upd-$n; lg=$L/prof-upd-$n.log
  fi
  key=$(ckey scene $e build/pico-play $SELF/hal/qemu/prof_plugin.c $SELF/hal/qemu/prof_split.py "$n $keys $skip $frames ${PROF_SPIKE:-0} ${PROF_UPD:-} ${PROF_TOP:-}")
  set -- $pre.frames $pre.pc $P/$n.ppm $P/$n.out $P/$n.picolog $lg $P/$n.line
  cget $key "$@" && exit 0
  PICOPLAY_PLUGIN="$PLUG,start=$gp,end=$ga,skip=$skip,spike=${PROF_SPIKE:-0},prefix=$pre" \
    build/pico-play --headless --frames $frames --keys "$keys" --seed 1 --elf "$e" --log $P/$n.picolog --ppm $P/$n.ppm > $P/$n.out 2>&1 \
    || { echo "$n FAILED (see $P/$n.out)" > $P/$n.line; exit 0; }
  python3 -I $SELF/hal/qemu/prof_split.py $n $pre $skip "$e" "$NM" "$A2L" $lg > $P/$n.line 2>&1 && { cput $key "$@"; exit 0; }
  echo "$n split FAILED: $(cat $P/$n.line)" > $P/$n.line
  exit 0
fi
if [ "$job" = flamerun ]; then       # one scene under the heat camera (started by --flame, one per core)
  n=$want; CC=$(cc_of); NM=${CC%gcc}nm; PLUG=$ROOT/$P/prof_plugin.so
  e=$(elf_of $n)
  [ -n "$e" ] || { echo "$n skipped (no night elf: --elf-night PATH)" > $P/$n.fline; exit 0; }
  keys=$(scene_keys $n); skip=$(scene_skip $n); gp=$(addr_of $e game_plan); ga=$(addr_of $e game_audio)
  camera() {   # $1 = file prefix: the plugin's files
    PICOPLAY_PLUGIN="$PLUG,start=$gp,end=$ga,skip=$skip,prefix=$1,flame=1,miss=$MISS,taken=$TAKEN,$XIPARGS,kb=${PROF_KB:-16}" \
      build/pico-play --headless --frames $frames --keys "$keys" --seed 1 --elf "$e" --log $1.picolog --ppm $1.ppm > $1.out 2>&1
  }
  key=$(ckey flame $e build/pico-play $SELF/hal/qemu/prof_plugin.c $SELF/hal/qemu/flame_fold.py "$n $keys $skip $frames $MISS $TAKEN $XIPARGS ${PROF_KB:-16} $FLAME_MODE $umax")
  set -- $P/fl-$n.cyc $P/fl-$n.frames $P/fl-$n.med $P/fl-$n.out $P/fl-$n.ppm $P/$n.folded $L/flame-$n.log $P/$n.fline
  [ -z "$det" ] && cget $key "$@" && exit 0
  rm -f $P/fl-$n.med
  camera $P/fl-$n || { echo "$n FAILED (see $P/fl-$n.out)" > $P/$n.fline; exit 0; }
  python3 -I $SELF/hal/qemu/flame_fold.py $n $P/fl-$n $skip "$e" "$NM" $P/$n.folded $L/flame-$n.log "$FLAME_MODE" $umax > $P/$n.fline 2>&1 && [ -z "$det" ] && cput $key "$@"
  if [ -n "$det" ]; then
    camera $P/fl2-$n && python3 -I $SELF/hal/qemu/flame_fold.py $n $P/fl2-$n $skip "$e" "$NM" $P/fl2-$n.folded $L/flame-$n-2.log "$FLAME_MODE" $umax > /dev/null 2>&1
    if cmp -s $P/$n.folded $P/fl2-$n.folded; then echo "e. determinism: two runs, identical folded files" >> $L/flame-$n.log
    else echo "e. determinism: FAILED, the two folded files differ" >> $L/flame-$n.log; echo "$n flame: FAIL: two runs differ" >> $P/$n.fline; fi
  fi
  exit 0
fi
if [ "$job" = statsrun ]; then       # one scene of the stats build: the counts to a file
  n=$want; e=$P/stats-day$TAG.elf; [ "$n" = night ] && e=$P/stats-night$TAG.elf
  build/pico-play --headless --frames $frames --keys "$(scene_keys $n)" --seed 1 --elf "$e" --log $P/stats-$n.picolog > $P/$n.statsout 2>&1
  grep '^STATS' $P/$n.statsout > $P/$n.stats || echo "STATS (none: see $P/$n.statsout)" > $P/$n.stats
  exit 0
fi
if [ "$job" = picsrun ]; then        # one scene, one frame count (side = DIR/FRAME): the last frame to a ppm
  n=$want; dir=${side%/*}; f=${side##*/}; e=$P/pics-day$TAG.elf; [ "$n" = night ] && e=$P/pics-night$TAG.elf
  build/pico-play --headless --frames $f --keys "$(scene_keys $n)" --seed 1 --elf "$e" --log /dev/null --ppm $dir/$n-$f.ppm > /dev/null 2>&1 || echo "$n $f FAILED"
  exit 0
fi
if [ "$job" = samerun ]; then        # one scene on one side (base or cur), the CRC of every frame to a file
  n=$want; k=day; [ "$n" = night ] && k=night; [ -n "$HX" ] && k=h-$n
  CC=$(cc_of); e=$P/$side-$k.elf; bin=$P/same-$n-$side.bin; key=
  ${CC%gcc}objcopy -O binary $e $bin && key=$(ckey same $bin build/pico-play "$(scene_keys $n) $frames")
  rm -f $bin
  [ -n "$key" ] && cget $key $P/same-$n-$side.hash && exit 0
  rm -f $P/same-$n-$side.hash
  build/pico-play --headless --frames $frames --keys "$(scene_keys $n)" --seed 1 --elf $e \
    --log $P/same-$n-$side.picolog --hash $P/same-$n-$side.hash > $P/same-$n-$side.out 2>&1 && { [ -n "$key" ] && cput $key $P/same-$n-$side.hash; exit 0; } || echo "$n $side FAILED (see $P/same-$n-$side.out)"
  exit 0
fi

ncpu=$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)
find "$CACHE" -mindepth 1 -maxdepth 1 -mtime +14 -exec rm -rf {} + 2>/dev/null
make -s build/pico-play >/dev/null || { echo "prof.sh: could not build build/pico-play" >&2; exit 1; }
# the elfs link the Makefile's objects by hand: build them first (once, so a new source is never missing)
make -s $MAKEVARS build/${HX}picoplay-auto.elf >/dev/null 2>&1 || { echo "prof.sh: could not build the picoplay-auto objects" >&2; exit 1; }

if [ -n "$pics" ]; then
  mkdir -p "$pics"
  ( build_elf . $ROOT/$P/pics-day$TAG.elf "" ) & ( build_elf . $ROOT/$P/pics-night$TAG.elf "$NIGHT_DEF" ) & wait
  [ -f $P/pics-day$TAG.elf ] && [ -f $P/pics-night$TAG.elf ] || exit 1
  for n in $want; do for f in 70 130 200 260; do echo "$n $pics/$f"; done; done | xargs -P "$ncpu" -L 1 sh -c '"$0"/prof.sh --pics-run $1 $2' "$SELF"
  ls "$pics"/*.ppm | wc -l | tr -d ' ' | sed 's/$/ pictures in '"$(echo $pics | sed 's/[\/&]/\\&/g')"'/'
  exit 0
fi

if [ -n "$stats" ]; then
  ( stale $P/stats-day$TAG.elf && build_elf . $ROOT/$P/stats-day$TAG.elf "-DLK_STATS" ) & ( stale $P/stats-night$TAG.elf && build_elf . $ROOT/$P/stats-night$TAG.elf "-DLK_STATS $NIGHT_DEF" ) & wait
  [ -f $P/stats-day$TAG.elf ] && [ -f $P/stats-night$TAG.elf ] || exit 1
  echo $want | tr ' ' '\n' | xargs -P "$ncpu" -I{} "$SELF/prof.sh" --stats-run {}
  for n in $want; do
    awk -v n=$n -v frames=$frames -v lg=$L/prof-$n.log '
      { for (i = 2; i <= NF; i++) { split($i, a, "="); v[a[1]] = a[2] + 0 } }
      END {
        if (!v["C4"]) { print n " no stats (see build/prof/" n ".statsout)"; exit }
        u4 = v["F4"] * 4; u2 = v["C2"]; tot = u4 + u2
        printf "%s: 4x4 flat %.0f%% | 2x2 fast-flat %.0f%% (light-lerped %.0f%%) slow-flat %.0f%% traced %.0f%% | rays/frame %.0f (miss %.0f%% leaf %.0f%% water %.0f%%, %.0f walk steps each)", n, 100 * u4 / tot, 100 * v["C2_FAST"] / tot, 100 * v["C2_LERP"] / tot, 100 * v["C2_FLATSLOW"] / tot, 100 * v["C2_TRACED"] / tot, v["RAYS"] / frames, 100 * v["R_MISS"] / v["RAYS"], 100 * v["R_LEAF"] / v["RAYS"], 100 * v["R_WATER"] / v["RAYS"], v["STEPS"] / v["RAYS"]
        k = split("LIGHT LOOK SAMEBLK BLOCK LEAFWALL MISS WATER CROSS FAR TCAP", w, " ")
        sp = v["C4"] - v["F4"]; tr = v["C2_TRACED"]
        printf " | 4x4 split by"; for (i = 1; i <= k; i++) if (v["S4_" w[i]]) printf " %s %.0f%%", tolower(w[i]), 100 * v["S4_" w[i]] / sp
        printf " | 2x2 traced by"; for (i = 1; i <= k; i++) if (v["T2_" w[i]]) printf " %s %.0f%%", tolower(w[i]), 100 * v["T2_" w[i]] / tr
        if (v["E2_INNER"] + v["E4_MIDS"]) printf " | edge-equal skippable: 2x2 inner rays %.0f%%, 4x4 mid rays %.0f%%", 100 * v["E2_SKIP"] / v["E2_INNER"], 100 * v["E4_SKIP"] / v["E4_MIDS"]
        if (v["SUN_RAYS"]) { printf " | sun march %.0f%% of rays, %.1f steps each, shaded at step", 100 * v["SUN_RAYS"] / v["RAYS"], v["SUN_N"] / v["SUN_RAYS"]; for (i = 0; i < 7; i++) printf " %d:%.1f%%", i + 1, 100 * v["SUN_H" i] / v["SUN_RAYS"]; printf " | sun map clears %.0f%% of the marches (wrong: %d; %d builds)", 100 * v["SUN_SKIP"] / v["SUN_RAYS"], v["SUN_BAD"], v["SM_BUILD"]; printf " | ao %.0f%% of rays", 100 * v["AO_RAYS"] / v["RAYS"] }
        px = v["PX"] / frames; c = 0
        while ((getline line < lg) > 0) {
          if (line ~ /^inline-aware, inclusive/) inc = 1
          if (inc && line ~ /^\| (color|tinted_body|tint_setup) \|/) { split(line, f, "|"); gsub(/[ ,]/, "", f[3]); c += f[3] }
        }
        if (c) printf " | colouring %.1f insns/px (%.0f px/frame)", c / px, px
        printf "\n"
      }' $P/$n.stats 
  done
  exit 0
fi

if [ -z "$same" ]; then
  # ---------------- the cost ----------------
  CC=$(cc_of); NM=${CC%gcc}nm; A2L=${CC%gcc}addr2line
  PLUG=$ROOT/$P/prof_plugin.so
  if [ ! -f $PLUG ] || [ $SELF/hal/qemu/prof_plugin.c -nt $PLUG ]; then
    inc=$(dirname "$(ls /opt/homebrew/include/qemu-plugin.h /usr/local/include/qemu-plugin.h /usr/include/qemu-plugin.h 2>/dev/null | head -1)")
    [ -f "$inc/qemu-plugin.h" ] || inc=$(dirname "$(find /opt/homebrew /usr/local /usr/include -name qemu-plugin.h 2>/dev/null | head -1)")
    cc -O2 -Wall -Wextra -shared -fPIC -undefined dynamic_lookup -I"$inc" $(pkg-config --cflags glib-2.0) \
       $SELF/hal/qemu/prof_plugin.c -o $PLUG || { echo "prof.sh: plugin build failed (needs qemu-plugin.h from brew's qemu and glib)" >&2; exit 1; }
  fi
  if [ -n "$flame" ]; then
    # ---------------- the heat camera ----------------
    if [ "${PROF_XIP:-qmi}" = simple ]; then dmiss=50; export XIPARGS="seq=-1,repl=lru"
    else dmiss=110; export XIPARGS="seq=${PROF_SEQ:-50},repl=random"; fi
    export PROF_MISS=${MISS:-$dmiss} PROF_TAKEN=${TAKEN:-2} PROF_UMAX=$umax PROF_DET=$det
    MISS=$PROF_MISS; TAKEN=$PROF_TAKEN
    if [ -n "$calib" ]; then
      { echo "calibration of the cycle model (xip ${PROF_XIP:-qmi}: miss $MISS, $XIPARGS, taken $TAKEN) against gem5 (PICO.md): cycles/frame on the measured frames of each scene"
        for m in "" --flash; do $SELF/prof.sh --flame $m $want 2>&1 | grep -v '^$'; done; } | tee $L/flame-calib.log
      echo "gem5, redrawn frames at one spot: all in flash 99.2 M cycles (CPI 4.2), hot in SRAM 34.1-35.7 M (CPI 1.5); compare the ratio and the CPI" | tee -a $L/flame-calib.log
      exit 0
    fi
    if [ -n "$flash" ]; then FLAME_MODE="all code in flash"; sfx=; else FLAME_MODE="hot code in SRAM (LK_HOT_SRAM, hal/qemu/link_hot.ld)"; sfx=-sram; fi
    export FLAME_MODE ELFSFX=$([ -n "$HX" ] && echo $sfx)
    if [ -z "$elf" ]; then
      elf=$ROOT/$P/day$sfx$TAG.elf; elf_night=$ROOT/$P/night$sfx$TAG.elf
      hs=; [ -z "$flash" ] && hs=-DLK_HOT_SRAM
      if [ -n "$HX" ]; then ELFSFX=$sfx; [ -z "$hs" ] || export ARMLD=$SELF/hal/qemu/link_hot.ld; hotel_build "$hs"; else
      ( stale $elf && { [ -z "$hs" ] || export ARMLD=$SELF/hal/qemu/link_hot.ld; build_elf . $elf "$hs"; } ) &
      ( stale $elf_night && { [ -z "$hs" ] || export ARMLD=$SELF/hal/qemu/link_hot.ld; build_elf . $elf_night "$hs $NIGHT_DEF"; } ) & wait
      [ -f $elf ] && [ -f $elf_night ] || exit 1; fi
    fi
    export ELF=$elf ELF_NIGHT=$elf_night
    for n in $want; do rm -f $P/$n.fline; done
    echo $want | tr ' ' '\n' | xargs -P "$ncpu" -I{} "$SELF/prof.sh" --flame-run {}
    rc=0
    for n in $want; do
      { cat $P/$n.fline 2>/dev/null || { echo "$n flame: no result"; rc=1; }; } | { [ -n "$hotscene" ] && cat >&2 || cat; }
      case $(cat $P/$n.fline 2>/dev/null) in *FAIL*|*FAILED*) rc=1;; esac
    done
    if [ -n "$hotscene" ]; then
      n=$hotscene; sk=$(scene_skip $n); nfr=$(( $(wc -l < $P/fl-$n.cyc) - sk ))
      tot=$(awk '{ t += $NF } END { print t }' $P/$n.folded)
      awk '{ w = $NF; $NF = ""; sub(/ $/, ""); print w "\t" $0 }' $P/$n.folded | sort -rn | head -10 \
        | awk -F'\t' -v t=$tot '{ printf "%.1f %s\n", 100 * $1 / t, $2 }'
      echo "total $((tot / nfr))"
      sed -n 's/.*unaccounted \([0-9.]*\)%.*/unaccounted \1/p' $P/$n.fline
    fi
    if [ -n "$measure" ]; then
      js=; tot=0
      for n in $want; do m=$(cat $P/fl-$n.med 2>/dev/null || echo 0); js="$js${js:+, }\"$n\": $m"; tot=$((tot + m)); done
      echo "{\"total\": $tot, \"scenes\": {$js}}"
    fi
    exit $rc
  fi
  if [ -z "$elf" ]; then
    elf=$ROOT/$P/day$TAG.elf; elf_night=$ROOT/$P/night$TAG.elf
    if [ -n "$HX" ]; then hotel_build ""; else
    ( stale $elf && build_elf . $elf "" ) & case " $want " in *" night "*) ( stale $elf_night && build_elf . $elf_night "$NIGHT_DEF" ) & ;; esac; wait
    [ -f $elf ] || exit 1; case " $want " in *" night "*) [ -f $elf_night ] || exit 1;; esac; fi
  fi
  export ELF=$elf ELF_NIGHT=$elf_night
  for n in $want; do rm -f $P/$n.line; done
  echo $want | tr ' ' '\n' | xargs -P "$ncpu" -I{} "$SELF/prof.sh" --scene {}
  worst=0; wn=
  for n in $want; do
    cat $P/$n.line
    p95=$(awk '{ if ($2=="draw") { split($3,a,"/"); print a[3] } }' $P/$n.line)
    [ -n "$p95" ] && if awk -v a="$p95" -v b="$worst" 'BEGIN{exit !(a>b)}'; then worst=$p95; wn=$n; fi
  done
  echo "worst p95 $worst M insns ($wn)${quick:+   [quick: $frames frames; not the full numbers]}"
  exit 0
fi

# ---------------- the same picture ----------------
CC=$(cc_of); [ -n "$CC" ] || exit 1
BASE_DIR=$ROOT/$P/same-base
git rev-parse --verify -q "$same^{commit}" >/dev/null || { echo "prof.sh: no git rev $same" >&2; exit 2; }
rm -rf $BASE_DIR; git worktree prune
git worktree add --detach -q $BASE_DIR "$same" || exit 1
trap 'git worktree remove --force '"$BASE_DIR"' >/dev/null 2>&1; rm -rf '"$BASE_DIR"'; git worktree prune' EXIT INT TERM
if [ -n "$HX" ]; then
  for n in $want; do for side in base cur; do
    dir=.; [ $side = base ] && dir=$BASE_DIR
    ( eval "build_elf $dir $ROOT/$P/$side-h-$n.elf \"$(hscene_flags $n)\"" ) &
  done; done; wait
  for n in $want; do for side in base cur; do [ -f $P/$side-h-$n.elf ] || exit 1; done; done
else
kinds=day; case " $want " in *" night "*) kinds='day night';; esac
for k in $kinds; do
  d=; [ $k = night ] && d=$NIGHT_DEF
  rm -f $P/base-$k.elf $P/cur-$k.elf
  ( build_elf $BASE_DIR $ROOT/$P/base-$k.elf "$d" ) &
  ( build_elf . $ROOT/$P/cur-$k.elf "$d" ) &
done; wait
for k in $kinds; do [ -f $P/base-$k.elf ] && [ -f $P/cur-$k.elf ] || exit 1; done
fi
for n in $want; do for s in base cur; do echo "$n $s"; done; done | xargs -P "$ncpu" -L 1 sh -c '"$0"/prof.sh --same-run $1 $2' "$SELF" 2>&1
bad=0
for n in $want; do
  if cmp -s $P/same-$n-base.hash $P/same-$n-cur.hash && [ -s $P/same-$n-cur.hash ]; then
    echo "$n same: $(wc -l < $P/same-$n-cur.hash | tr -d ' ') frames"
  else
    bad=1
    d=$(diff $P/same-$n-base.hash $P/same-$n-cur.hash | grep '^[<>]' | head -1 | awk '{print $2}')
    echo "$n DIFFERS: first different frame ${d:-?} (base $P/same-$n-base.hash, now $P/same-$n-cur.hash)"
  fi
done
[ $bad = 0 ] && echo "same picture as $same${quick:+   [quick: $want, $frames frames; run without --quick before landing]}" || echo "picture differs from $same"
exit $bad

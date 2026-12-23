#!/bin/sh
# scenes.sh - the owner's real play on the Pico 2 model: frames over 33.3 ms in pico-play (QEMU Cortex-M33 + the board's timing
# model, hal/picoplay_view.c), per scene. One line a scene: "NAME over/total (pct) max ms", exit 1 when walk+turn or fly+turn or any
# listed scene has more than 5% of its frames over (PICO.md, "The frame governor").
# RAWSEQ=DIR: also write DIR/NAME.raw, every frame's screen (320x240 rgb24 appended; the web page's budget video, web/README.md).
# usage: ./scenes.sh [--check] [--csv DIR] [SCENE...]    scenes: arrive walk walkturn walkguide flyguide fly flyturn flydiag title titlegal titlesub cave2fly cave2turn cave4fly cave4turn
#   --check: only the scenes the regression holds (walkturn walkguide flyturn flydiag title), exit 1 over 5%.
#   photos, photosship: the PHOTOS screen (15 photos taken in a row; thumbnails made, then opened, stepped): several lines (see photos_report).
#   photos has real blob storage for slot 1 (-DPP_PHOTOS, hal_picoplay.c); photosship is pico-play as shipped (blobs of 1 KB: no thumbnail fits).
# Each scene is its own elf (the hooks of lightkeep.c: LK_AUTO_MODE/SEED/AT), built once per flag set into build/scenes/ (rebuilt when a source is newer).
# The runner is the console's; the game is the folder it runs for: GAME=dir (default: the current folder), PROF_SRC = its source folders.
SELF=$(cd "$(dirname "$0")" && pwd)
GAME=${GAME:-$(pwd)}; PROF_SRC=${PROF_SRC:-src}; export GAME PROF_SRC
cd "$GAME" || exit 1
ROOT=$(pwd); D=build/scenes; mkdir -p $D build/log
check=; csvdir=; want=
while [ $# -gt 0 ]; do case $1 in --check) check=1;; --csv) csvdir=$2; shift;; -*) echo "scenes.sh: unknown option $1" >&2; exit 2;; *) want="$want $1";; esac; shift; done
HX=; [ "$HOTEL" = 1 ] && { HX=hotel-; . ./scenes.inc; }   # HOTEL=1 ./scenes.sh: the hotel scenes (MEASURE.md), their own images (build/scenes/h-*.elf) and summary
if [ -z "$want" ] && [ -n "$HX" ]; then want="$HSCENES hnight"; [ -n "$check" ] && want="$HSCENES"; fi
[ -n "$want" ] || { [ -n "$check" ] && want='walkturn walkguide flyturn flydiag title' || want='walk walkturn walkguide flyguide fly flyturn flydiag title cave2fly cave2turn cave4fly cave4turn'; }
FLY='4:A,8:A,12-40:A,'
# the photos scenes: UP opens the camera (30), 15 shots two frames apart (40-68; a shot inside the 3-frame flash gets no thumbnail, so only the last has
# one), turning and flying between; START B START leaves the camera, the pause menu's PHOTOS (3 x DOWN, A at 114) opens the grid, which makes the missing
# pictures one photo at a time in the background (a photo's world takes ~72 frames, a batch a frame); A (150) opens the newest photo in the middle of that;
# RIGHT, LEFT, RIGHT step (260, 350, 440), each given time to finish; B back to the grid (530); B leaves to the game (600), which waits for the live world.
PHK='30:UP,40-76:LY=127,40-76:RX=60,650:START,654:B,660:START,664:DOWN,667:DOWN,670:DOWN,674:A,710:A,820:RIGHT,910:LEFT,1000:RIGHT,1090:B,1160:B'
for f in 40 60 80 100 120 140 160 180 200 220 240 260 280 300; do PHK="$PHK,$f:R"; done   # (the shutter is not ready while the new world arrives and while a photo is stored: the clicks that find it so make no photo; one is taken, and the camera is left once it is stored)
TAK='30:UP'; for f in 220 230 240; do TAK="$TAK,$f:R"; done   # the take scenes: the camera, clicks till one is taken (frames of its recording: LK_TAKELOG, take_report)
# the title of that world: the pause menu is open at 699 (PHOTOS row), 2 x DOWN to SAVE AND QUIT, A, A answers the BYE screen; the title's first frames load
# the shots' world (about a second), so its frames count from 800
TLK="$PHK,1264:DOWN,1268:DOWN,1272:A,1300:A"
# the hotel scenes: elf-key | flags | keys | frames (walk: the stick forward; turn: turning; hnight: a night's play, the tools used, the lamp out and lit, a thing taken)
HNIGHT='0-1499:LY=127,60-90:RX=100,200:L,230:X,260:L,300:R,400:UP,430:UP,500:L,700-760:RX=-100,800:SELECT,900:X,930:L,1200-1260:RX=100'
hspec() { f=$(hscene_flags $1); case $1 in
  hlobby|hroom3|hroof) echo "h-$1|$f|0-999:RX=100|440";;
  hhall|hlamps7|hhall8|hteam4) echo "h-$1|$f|0-999:LY=127|440";;
  hnight) echo "h-$1|$f|$HNIGHT|1500";;
  *) return 1;; esac; }
# scene: elf-key | extra flags | keys | frames
spec() { [ -n "$HX" ] && { hspec $1; return; }; case $1 in
  walk)      echo "land||0-999:LY=127|440";;
  arrive)    echo "land||0-999:LY=0|260";;   # the world's first frames, the arrival counted from frame 0 (the others skip 60)
  walkturn)  echo "land||0-999:LY=127,0-999:RX=100|440";;
  walkguide) echo "landg|-DLK_AUTO_GUIDE=60|0-999:LY=127,0-999:RX=100|440";;   # walkturn with the guide's marker on (it moves every frame)
  flyguide)  echo "flyg|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_GUIDE=60|${FLY}20-999:LY=127,20-999:RX=100|440";;
  fly)       echo "fly|-DLK_AUTO_MODE=MODE_CREATIVE|${FLY}20-999:LY=127|440";;
  flyturn)   echo "fly|-DLK_AUTO_MODE=MODE_CREATIVE|${FLY}20-999:LY=127,20-999:RX=100|440";;
  flydiag)   echo "fly|-DLK_AUTO_MODE=MODE_CREATIVE|${FLY}20-999:LY=127,20-999:LX=127|440";;
  cave2fly)  echo "cave2|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=2 -DLK_AUTO_CAVE|${FLY}20-999:LY=127|340";;
  cave2turn) echo "cave2|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=2 -DLK_AUTO_CAVE|${FLY}20-999:LY=127,20-999:RX=100|340";;
  cave4fly)  echo "cave4|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=4 -DLK_AUTO_CAVE|${FLY}20-999:LY=127|340";;
  cave4turn) echo "cave4|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=4 -DLK_AUTO_CAVE|${FLY}20-999:LY=127,20-999:RX=100|340";;
  cave4max)  echo "cave4|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=4 -DLK_AUTO_CAVE|${FLY}20-999:LY=127,20-999:LX=127,20-999:RX=127|340";;   # the stress scene: fly at full stick, strafing and turning at the fastest rate, in a cave
  cave2max)  echo "cave2|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=2 -DLK_AUTO_CAVE|${FLY}20-999:LY=127,20-999:LX=127,20-999:RX=127|340";;
  flymax)    echo "fly|-DLK_AUTO_MODE=MODE_CREATIVE|${FLY}20-999:LY=127,20-999:LX=127,20-999:RX=127|440";;
  cavet[0-9]*) n=${1#cavet}; echo "cave$n|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SEED=$n -DLK_AUTO_CAVE|${FLY}20-999:LY=127,20-999:RX=100|340";;   # cave seed N, fly and turn (hunt for the worst cave)
  photos)    echo "photos|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16|$PHK|1260";;
  takedry)   echo "take|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16 -DLK_TAKELOG $TAKEX|$TAK|900";;
  takeshore) echo "takeshore|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16 -DLK_TAKELOG $TAKEX -DLK_AUTO_INIT='auto_seek(1,0,200)'|$TAK|900";;
  takewater) echo "takewater|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16 -DLK_TAKELOG $TAKEX -DLK_AUTO_INIT='auto_seek(1,1,200)'|$TAK|900";;
  title)     echo "photos|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16|$TLK|3360";;
  titlegal)  echo "photos|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16|$TLK,1460:DOWN,1464:DOWN,1468:A,1660:DOWN,1664:DOWN|3360";;
  titlesub)  echo "photos|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1 -DPP_PHOTOS -DSMALLS=16|$TLK,1460:DOWN,1464:A|3360";;
  photosship) echo "photosship|-DLK_AUTO_MODE=MODE_CREATIVE -DLK_AUTO_SLOT=1|$PHK|1260";;
  *) return 1;; esac; }
make -s build/pico-play >/dev/null || exit 1
make -s build/${HX}picoplay-auto.elf >/dev/null 2>&1 || { echo "scenes.sh: could not build the picoplay-auto objects" >&2; exit 1; }   # (the elfs below link these objects by hand: a stale one measured the old code)
stale() { [ ! -f "$1" ] || [ -n "$(find "$SELF/core" "$SELF/hal" "$SELF/include" $PROF_SRC Makefile "$SELF/console.mk" "$SELF/scenes.sh" -newer "$1" \( -name '*.c' -o -name '*.h' -o -name '*.ld' -o -name Makefile -o -name scenes.sh \) 2>/dev/null | head -1)" ]; }
build() {
  IFS='|' read -r key flags keys frames <<EOF2
$(spec $1)
EOF2
  e=$D/$key.elf
  # the flags reach every compile (make armvar: its own object dir per flag set, ccache); a flag change or a newer source rebuilds
  if stale $e || [ "$(cat $e.flags 2>/dev/null)" != "$flags" ]; then
    make -s armvar OUT=$e ARMX="$flags" > $D/$key.log 2>&1 && echo "$flags" > $e.flags || echo "$1: build failed ($D/$key.log)"
  fi
}
run() {
  n=$1; IFS='|' read -r key flags keys frames <<EOF2
$(spec $n)
EOF2
  e=$D/$key.elf
  csv=$D/$n.csv; [ -n "$csvdir" ] && csv=$csvdir/$n.csv
  build/pico-play --headless --frames "$frames" --keys "$keys" --elf $e --log /dev/null --csv $csv --skip 60 ${PPM:+--ppm $PPM/$n.ppm} ${RAWSEQ:+--rawseq $RAWSEQ/$n.raw} > $D/$n.out 2>&1
  # (csv column 7 is frame_ms, never under the 33.3 target: over = longer than 33.4 ms)
  case $n in take*) take_report $n >> $D/photos.txt; return;; esac
  case $n in photos*) NAME=$n photos_report $n >> $D/photos.txt; cat $D/$n.out | grep -a 'blob writes' | sed "s/^/$n: /" >> $D/photos.txt; return;; esac
  from=60; case $n in arrive) from=0;; title) from=1360;; titlegal|titlesub) from=1560;; esac
  awk -v n=$n -v from=$from 'NR>from { t++; if ($7 > 33.4) o++; if ($7 > m) m = $7 } END { printf "%-10s %3d/%d (%.1f%%) max %.1f ms\n", n, o, t, 100*o/t, m }' $csv
}
# photos_report NAME: one line a moment (csv: frame update_insns audio draw rects cpu_ms frame_ms job_insns): frames in the window [from, to) over 33.3 ms,
# the worst frame ms, the model's time (sum of frame ms), the update's insns in the worst frame; and the show() frames (update over 20 M insns) of the grid's first fill.
photos_report() {
  csv=$D/$1.csv
  for w in "taking 30 674" "grid_fill 674 710" "open_photo(A) 710 820" "step_next 820 910" "step_prev 910 1000" "step_next2 1000 1090" "back_to_grid(B) 1090 1160" "leave_to_play(B) 1160 1260"; do
    set -- $w; awk -v n="$1" -v a=$2 -v b=$3 -v scn=$NAME '$1>=a && $1<b { t++; s+=$7; if ($7>33.4) o++; if ($7>m) { m=$7; u=$2 } if ($2>20000000) k++ } END { printf "%-10s %-20s frames %d-%d: over %d/%d, worst %.0f ms (update %.1f M insns), model time %.0f ms, show() frames %d\n", scn, n, a, b-1, o, t, m, u/1e6, s, k }' $csv
  done
}
for n in $want; do spec $n >/dev/null || { echo "scenes.sh: no scene $n" >&2; exit 2; }; done
# take_report NAME: the frames of the photo taken (LK_TAKELOG: draw, pack, write steps), and the frames over 33.3 ms from the first click on.
take_report() { grep -a TAKE $D/$1.out | sed "s/^/$1 /" | tr '\n' ' '; awk '$1>=41 { if ($7>m) m=$7; if ($7>33.4) o++ } END { printf "| %d frames over 33.3 ms, worst %.1f ms\n", o, m }' $D/$1.csv; }
rm -f $D/photos.txt
# (one build a key: scenes that share an elf must not build it twice at once)
seen=; for n in $want; do k=$(spec $n | cut -d"|" -f1); case " $seen " in *" $k "*) ;; *) seen="$seen $k"; build $n & ;; esac; done; wait
for n in $want; do run $n & done | sort > $D/summary.txt; wait
cat $D/summary.txt; [ -f $D/photos.txt ] && cat $D/photos.txt
rc=0
if [ -n "$check" ]; then awk '{ split($2, a, "/"); if (a[1] * 20 > a[2]) { bad = 1 } } END { exit bad }' $D/summary.txt || { echo "scenes: over 5%"; rc=1; }; fi
exit $rc
